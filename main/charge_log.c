#include "charge_log.h"
#include "device_storage.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <stdlib.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

enum {
    SHARED,
    TYPE_C2,
    TYPE_A2,
    ESP_DIE,
    SW_DIE,
    BUS_LOST,
    HIGH_START,
    HIGH_END,
    MANUAL,
    SOURCES,
    STALE_MS = 3500U,
    SAVE_INTERVAL_MS = 5000U,
    LOG_VERSION = 1U,
    POPUP_MS = 12000U,
    ROTATE_MS = 6000U,
    HIGH_REARM_MS = 60000U,
    HIGH_END_MV = 16000U,
    SW_WARNING_C = 100U,
    ESP_WARNING_C = 85U,
    HYSTERESIS_C = 5U,
    PD_READY = 4U,
    PD_REV3 = 2U,
    CABLE_5A = 8U,
    AUX_MASK = 0x17U,
    FIRST_VALID_TIME = 1704067200U,
    MS_PER_SECOND = 1000U,
    US_PER_MS = 1000U,
    LOG_TEXT_BYTES = 720U
};

typedef struct {
    uint16_t mv, c_ma, a_ma;
    int32_t vin_mv, pd_mv, pd_ma;
    int16_t pd, cable;
    uint32_t ms;
} reading_t;

typedef struct {
    uint32_t version, sequence, epoch, ms, flags;
    reading_t before, now;
    int16_t sw_c, esp_c;
    int16_t fault[3];
    uint8_t source, address;
} record_t;

typedef struct {
    record_t item[CHARGE_LOG_SIZE];
    record_t popup;
    uint8_t count;
    bool error;
} journal_t;
static portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
static journal_t journal;
static record_t manual;
static SemaphoreHandle_t writer;
// 只有采样任务维护边沿状态。Flash 访问和格式化均在临界区外。
static reading_t last, previous, aux[2];
static int16_t sw_c = -1, esp_c = -1;
static uint32_t active[SOURCES];
static uint32_t last_high_ms[SOURCES];
static uint8_t address;
static bool online, high;
static const char *const keys[CHARGE_LOG_SIZE] = {"e0", "e1", "e2", "e3", "e4", "e5", "e6", "e7"};

static uint32_t uptime_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / US_PER_MS);
}

static void insert_record(const record_t *entry)
{
    uint8_t pos = journal.count;
    if (pos < CHARGE_LOG_SIZE)
        journal.count++;
    else
        pos--;
    while (pos && journal.item[pos - 1].sequence < entry->sequence) {
        journal.item[pos] = journal.item[pos - 1];
        pos--;
    }
    journal.item[pos] = *entry;
}

void charge_log_init(void)
{
    writer = xSemaphoreCreateMutex();
    if (!writer) {
        journal.error = true;
        ESP_LOGE("CHGLOG", "log writer unavailable");
        return;
    }
    nvs_handle_t handle;
    esp_err_t err = storage_open("chargeLog", NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND)
        return;
    if (err != ESP_OK) {
        journal.error = true;
        ESP_LOGW("CHGLOG", "open failed %d", err);
        return;
    }
    for (size_t i = 0; i < CHARGE_LOG_SIZE; ++i) {
        record_t entry;
        size_t size = sizeof(entry);
        err = nvs_get_blob(handle, keys[i], &entry, &size);
        if (err == ESP_ERR_NVS_NOT_FOUND)
            continue;
        if (err != ESP_OK || size != sizeof(entry) || entry.version != LOG_VERSION ||
            entry.source >= SOURCES || !entry.sequence || entry.sequence % CHARGE_LOG_SIZE != i) {
            journal.error = true;
            ESP_LOGW("CHGLOG", "invalid slot %u", (unsigned)i);
            continue;
        }
        insert_record(&entry);
    }
    nvs_close(handle);
}

static esp_err_t store_record(const record_t *entry)
{
    nvs_handle_t handle;
    esp_err_t err = storage_open("chargeLog", NVS_READWRITE, &handle);
    if (err != ESP_OK)
        return err;
    err = nvs_set_blob(handle, keys[entry->sequence % CHARGE_LOG_SIZE], entry, sizeof(*entry));
    if (err == ESP_OK)
        err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

static esp_err_t publish(record_t entry)
{
    if (!writer || xSemaphoreTake(writer, portMAX_DELAY) != pdTRUE)
        return ESP_ERR_INVALID_STATE;
    entry.sequence = journal.item[0].sequence + 1U;
    bool alarm = entry.source < HIGH_START;
    esp_err_t err = store_record(&entry);
    if (err != ESP_OK)
        ESP_LOGW("CHGLOG", "save failed %d", err);
    portENTER_CRITICAL(&guard);
    if (err != ESP_OK)
        journal.error = true;
    insert_record(&entry);
    if (alarm)
        journal.popup = entry;
    portEXIT_CRITICAL(&guard);
    if (xSemaphoreGive(writer) != pdTRUE)
        return ESP_ERR_INVALID_STATE;
    return err;
}

esp_err_t charge_log_save(void)
{
    // 命令入口按 command_lock 串行执行，避免重复点击消耗 Flash 寿命。
    static uint32_t saved_ms;
    uint32_t now = uptime_ms();
    portENTER_CRITICAL(&guard);
    record_t entry = manual;
    portEXIT_CRITICAL(&guard);
    if (!entry.now.ms || now - entry.now.ms > STALE_MS)
        return ESP_ERR_INVALID_STATE;
    if (saved_ms && now - saved_ms < SAVE_INTERVAL_MS)
        return ESP_ERR_TIMEOUT;
    esp_err_t err = publish(entry);
    if (err == ESP_OK)
        saved_ms = now;
    return err;
}

static void record_event(uint8_t source, uint32_t flags, const reading_t *before,
                         const reading_t *now, const charge_diag_sample_t *sample)
{
    uint32_t ms = uptime_ms();
    if (source == HIGH_START || source == HIGH_END) {
        // 协商抖动时限制普通日志写入，保护位新置位仍单独保存。
        if (last_high_ms[source] && ms - last_high_ms[source] < HIGH_REARM_MS)
            return;
        last_high_ms[source] = ms;
    }
    time_t epoch = time(NULL);
    record_t entry = {.version = LOG_VERSION,
                      .ms = ms,
                      .epoch = epoch >= FIRST_VALID_TIME ? (uint32_t)epoch : 0U,
                      .source = source,
                      .flags = flags,
                      .address = address,
                      .before = *before,
                      .now = *now,
                      .sw_c = sw_c,
                      .esp_c = esp_c,
                      .fault = {-1, -1, -1}};
    if (sample) {
        entry.sw_c = sample->die_c > 0 ? sample->die_c : -1;
        entry.fault[0] = sample->fault0;
        entry.fault[1] = sample->fault1;
        entry.fault[2] = sample->fault2;
    }
    if (source == MANUAL) {
        portENTER_CRITICAL(&guard);
        manual = entry;
        portEXIT_CRITICAL(&guard);
    } else if (publish(entry) != ESP_OK) {
        ESP_LOGW("CHGLOG", "record not persistent");
    }
}

static uint32_t update_faults(const charge_diag_sample_t *s)
{
    const int16_t bytes[] = {s->fault0, s->fault1, s->fault2};
    const uint32_t masks[] = {0xffU, 0xffU, 0x07U};
    uint32_t prior = active[SHARED];
    for (size_t i = 0; i < sizeof(bytes) / sizeof(bytes[0]); ++i) {
        // 无效读数保持上一次状态，避免把下一帧锁存的同一故障误当成新故障。
        if (bytes[i] < 0)
            continue;
        unsigned shift = 8U * i;
        active[SHARED] &= ~(masks[i] << shift);
        active[SHARED] |= ((uint32_t)bytes[i] & masks[i]) << shift;
    }
    return active[SHARED] & ~prior;
}

void charge_log_bus(const charge_diag_sample_t *s, bool detailed)
{
    if (!online || address != s->address) {
        last = (reading_t){.vin_mv = -1, .pd = -1, .cable = -1};
        active[SHARED] = 0;
        high = false;
    }
    address = s->address;
    online = true;
    reading_t now = last;
    now.ms = s->uptime_ms;
    now.mv = s->output_mv;
    now.c_ma = s->c1_ma;
    now.a_ma = s->a1_ma;
    if (detailed) {
        now.vin_mv = s->input_mv;
        now.pd = s->pd_status;
        now.pd_mv = s->request_mv;
        now.pd_ma = s->request_ma;
        now.cable = s->cable_status;
        record_event(MANUAL, 0, &last, &now, s);
        uint32_t flags = update_faults(s);
        bool started = !high && now.mv >= CHARGE_LOG_HIGH_MV;
        bool ended = high && now.mv < HIGH_END_MV;
        if (flags)
            record_event(SHARED, flags, &last, &now, s);
        else if (started || ended)
            record_event(started ? HIGH_START : HIGH_END, 0, &last, &now, s);
        if (started || ended)
            high = started;
    }
    previous = last;
    last = now;
}

void charge_log_offline(void)
{
    if (!online)
        return;
    online = false;
    portENTER_CRITICAL(&guard);
    manual.now.ms = 0;
    portEXIT_CRITICAL(&guard);
    reading_t empty = {0};
    record_event(BUS_LOST, 0, &last, &empty, NULL);
    last = empty;
    previous = empty;
}

void charge_log_aux(uint8_t channel, uint8_t fault, uint16_t mv, uint16_t ma)
{
    if (channel >= sizeof(aux) / sizeof(aux[0]))
        return;
    uint8_t source = TYPE_C2 + channel;
    uint32_t flags = fault & AUX_MASK;
    reading_t now = {.ms = uptime_ms(), .mv = mv, .c_ma = ma, .vin_mv = -1, .pd = -1};
    if (flags & ~active[source])
        record_event(source, flags & ~active[source], &aux[channel], &now, NULL);
    active[source] = flags;
    aux[channel] = now;
}

static void check_heat(uint8_t source, int16_t temp, int16_t threshold)
{
    if (temp <= 0)
        return;
    if (temp >= threshold && !active[source]) {
        active[source] = 1;
        // 同一帧已捕捉到硬件温度标志时，保留带寄存器现场的原始告警。
        if (source != SW_DIE || !(active[SHARED] & 0x4080U))
            record_event(source, 0, &previous, &last, NULL);
    } else if (temp <= threshold - HYSTERESIS_C)
        active[source] = 0;
}

void charge_log_temperatures(int32_t sw, float esp)
{
    sw_c = sw > 0 && sw <= 160 ? (int16_t)sw : -1;
    esp_c = esp > 0 && esp <= 150 ? (int16_t)esp : -1;
    check_heat(ESP_DIE, esp_c, ESP_WARNING_C);
    check_heat(SW_DIE, sw_c, SW_WARNING_C);
}

static const char *cause(const record_t *e)
{
    if (e->source == MANUAL)
        return "手动保存";
    if (e->source == HIGH_START)
        return "高压接入";
    if (e->source == HIGH_END)
        return "高压结束";
    if (e->source == BUS_LOST)
        return "通信中断";
    if (e->source == SW_DIE || e->source == ESP_DIE)
        return "高温提醒";
    if (e->source == TYPE_C2 || e->source == TYPE_A2) {
        if (e->flags & 2U)
            return "过温保护";
        if (e->flags & 1U)
            return "输出短路";
        return e->flags & 16U ? "输入过压" : "温度预警";
    }
    static const struct {
        uint32_t mask;
        const char *reason;
    } faults[] = {{0x80U, "过温保护"},   {0x100U, "输出短路"},  {0x800U, "输入欠压"},
                  {0x1000U, "输入过压"}, {0x2000U, "输出欠压"}, {0x600U, "输出过压"},
                  {0x4000U, "温度预警"}, {0x60U, "VCONN 过流"}, {0x18U, "CC 过压"},
                  {0x06U, "DP/DM 过压"}, {1U, "LPS 保护"}};
    for (size_t i = 0; i < sizeof(faults) / sizeof(faults[0]); ++i)
        if (e->flags & faults[i].mask)
            return faults[i].reason;
    return "DP/DM 弱短路";
}

static void format_sample(char *line, size_t size, const reading_t *r, bool single)
{
    if (!r->ms) {
        snprintf(line, size, "暂无采样");
        return;
    }
    if (single) {
        snprintf(line, size, "%.2f V    %.2f A    %.1f W", r->mv / 1000., r->c_ma / 1000.,
                 (double)r->mv * r->c_ma / 1000000.);
        return;
    }
    char vin[16] = "--";
    if (r->vin_mv >= 0)
        snprintf(vin, sizeof(vin), "%.2f", r->vin_mv / 1000.);
    snprintf(line, size, "IN %s V    OUT %.2f V    C1 %.2f A    A1 %.2f A", vin, r->mv / 1000.,
             r->c_ma / 1000., r->a_ma / 1000.);
}

static void format_record(const record_t *e, charge_log_view_t *v)
{
    static const char *const sources[SOURCES] = {"C1/A1",  "C2",    "A2",    "ESP32", "SW3566",
                                                 "SW3566", "C1/A1", "C1/A1", "C1/A1"};
    v->sequence = e->sequence;
    snprintf(v->title, sizeof(v->title), "%s   %s", sources[e->source], cause(e));
    time_t epoch = e->epoch;
    struct tm tm;
    if (!epoch || !localtime_r(&epoch, &tm) ||
        !strftime(v->stamp, sizeof(v->stamp), "%Y-%m-%d %H:%M:%S", &tm))
        snprintf(v->stamp, sizeof(v->stamp), "上电 +%" PRIu32 " s", e->ms / MS_PER_SECOND);
    bool single = e->source == TYPE_C2 || e->source == TYPE_A2;
    format_sample(v->before, sizeof(v->before), &e->before, single);
    format_sample(v->after, sizeof(v->after), &e->now, single);
    const reading_t *pd = &e->now;
    bool prior = pd->pd < 0 || !(pd->pd & PD_READY);
    if (prior)
        pd = &e->before;
    char contract[64] = "PD --";
    if (!single && pd->pd >= 0 && (pd->pd & PD_READY) && pd->pd_mv >= 0 && pd->pd_ma >= 0)
        snprintf(contract, sizeof(contract), "%s%s %.2f V / %.2f A    5A线 %s", prior ? "前" : "",
                 pd->pd & PD_REV3 ? "PD3" : "PD", pd->pd_mv / 1000., pd->pd_ma / 1000.,
                 pd->pd & CABLE_5A ? "是" : "否");
    if (single)
        contract[0] = 0;
    char sw[8] = "--", esp[8] = "--";
    if (e->sw_c > 0)
        snprintf(sw, sizeof(sw), "%d", e->sw_c);
    if (e->esp_c > 0)
        snprintf(esp, sizeof(esp), "%d", e->esp_c);
    snprintf(v->detail, sizeof(v->detail), "%s    SW3566 %s℃    ESP32 %s℃", contract, sw, esp);
    if (single) {
        snprintf(v->raw, sizeof(v->raw), "SW3526    0x0B    +%02X", (unsigned)e->flags);
    } else if (e->source == BUS_LOST) {
        snprintf(v->raw, sizeof(v->raw), "I2C 0x%02X    未收到响应", e->address);
    } else if (e->source == ESP_DIE || e->source == SW_DIE) {
        snprintf(v->raw, sizeof(v->raw), "提醒阈值 %u℃",
                 e->source == ESP_DIE ? ESP_WARNING_C : SW_WARNING_C);
    } else {
        char raw[3][4] = {"--", "--", "--"};
        for (size_t i = 0; i < sizeof(e->fault) / sizeof(e->fault[0]); ++i)
            if (e->fault[i] >= 0)
                snprintf(raw[i], sizeof(raw[i]), "%02X", (uint8_t)e->fault[i]);
        snprintf(v->raw, sizeof(v->raw), "0x89 / 8A / 8B    %s  %s  %s    +%" PRIu32 " ms", raw[0],
                 raw[1], raw[2], e->ms);
    }
}

static bool show_popup(const record_t *e, uint32_t ms)
{
    return e->sequence && ms - e->ms < POPUP_MS;
}

void charge_log_view(charge_log_view_t *v, bool history)
{
    static uint32_t start, first;
    uint32_t ms = uptime_ms();
    record_t entry = {0};
    *v = (charge_log_view_t){0};
    portENTER_CRITICAL(&guard);
    v->count = journal.count;
    v->unsaved = journal.error;
    v->popup = show_popup(&journal.popup, ms);
    if (v->popup || !history)
        first = 0;
    if (v->popup)
        entry = journal.popup;
    else if (history && v->count) {
        if (first != journal.item[0].sequence) {
            first = journal.item[0].sequence;
            start = ms;
        }
        v->index = ((ms - start) / ROTATE_MS) % v->count;
        entry = journal.item[v->index];
    }
    portEXIT_CRITICAL(&guard);
    if (entry.sequence)
        format_record(&entry, v);
}

static const char *log_byte(char out[4], int16_t value)
{
    if (value < 0 || value > UINT8_MAX)
        return "--";
    return snprintf(out, 4, "%02X", (unsigned)value) == 2 ? out : "--";
}

static bool append_pd_trace(char *out, size_t room, const record_t *e)
{
    // 沿用原来的 NVS 记录格式。电压和电流每帧刷新，PD 字段取最近一次完整诊断。
    if (!e->before.ms || !e->now.ms ||
        (e->source != SHARED && e->source != HIGH_START && e->source != HIGH_END &&
         e->source != MANUAL))
        return true;
    char raw[4][4];
    int n = snprintf(out, room,
                     "\n采样间隔 %" PRIu32 " ms    C1 %u → %u mA    A1 %u → %u mA"
                     "\n0x88/8D    %s %s → %s %s",
                     e->now.ms - e->before.ms, (unsigned)e->before.c_ma, (unsigned)e->now.c_ma,
                     (unsigned)e->before.a_ma, (unsigned)e->now.a_ma,
                     log_byte(raw[0], e->before.pd), log_byte(raw[1], e->before.cable),
                     log_byte(raw[2], e->now.pd), log_byte(raw[3], e->now.cable));
    return n >= 0 && (size_t)n < room;
}

static bool write_record(status_stream_t *out, const char *key, const record_t *entry)
{
    charge_log_view_t v = {0};
    format_record(entry, &v);
    char line[LOG_TEXT_BYTES];
    int n = snprintf(line, sizeof(line), "#%" PRIu32 "   %s   %s\n之前    %s\n当时    %s\n%s\n%s",
                     v.sequence, v.title, v.stamp, v.before, v.after, v.detail, v.raw);
    return n >= 0 && (size_t)n < sizeof(line) &&
           append_pd_trace(line + n, sizeof(line) - (size_t)n, entry) &&
           status_text(out, key, line);
}

bool charge_log_json(status_stream_t *out)
{
    // 实时诊断已退出后才取日志快照。只在临界区复制，逐行发送无需申请八条长字符串。
    journal_t snap;
    portENTER_CRITICAL(&guard);
    snap = journal;
    portEXIT_CRITICAL(&guard);
    if (!status_bool(out, "logError", snap.error) || !status_array(out, "history"))
        return false;
    for (size_t i = 0; i < snap.count; ++i) {
        if (!write_record(out, NULL, &snap.item[i]))
            return false;
    }
    if (!status_end(out))
        return false;
    if (!show_popup(&snap.popup, uptime_ms()))
        return true;
    return write_record(out, "alert", &snap.popup) &&
           status_number(out, "alertId", snap.popup.sequence);
}
