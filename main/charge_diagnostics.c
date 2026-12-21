#include "charge_diagnostics.h"
#include "charge_log.h"
#include "freertos/FreeRTOS.h"
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>

enum {
    DIAG_EVENT_LIMIT = 12U,
    DIAG_MS_PER_SECOND = 1000U,
    DIAG_MILLI_PER_UNIT = 1000U,
    DIAG_PORT_ONLINE = 1U << 7U,
    DIAG_PORT_FAST = 1U << 6U,
    DIAG_PROTOCOL_MASK = 0x3eU,
    DIAG_PROTOCOL_SHIFT = 1U,
    DIAG_BUCK_ON = 1U << 7U,
    DIAG_C1_PATH = 1U << 6U,
    DIAG_A1_PATH = 1U << 5U,
    DIAG_C1_DPDM = 1U << 2U,
    DIAG_A1_DPDM = 1U << 1U,
    DIAG_A1_PRESENT = 1U,
    DIAG_PD3 = 1U << 1U,
    DIAG_PD_READY = 1U << 2U,
    DIAG_PD_5A = 1U << 3U,
    DIAG_XIAOMI_CABLE = 1U << 7U,
    DIAG_C1_EMARKER = 1U << 6U,
    DIAG_PD_CERT = 1U << 4U,
    DIAG_UFCS0 = 1U << 7U,
    DIAG_UFCS1 = 1U << 6U,
    DIAG_UFCS2 = 1U << 5U,
    DIAG_FAULT2_MASK = 0x07U,
    DIAG_FAULT_TEXT_BYTES = 352U,
    DIAG_VALUE_TEXT_BYTES = 20U,
    DIAG_LINE_BYTES = 512U,
};

typedef struct {
    charge_diag_sample_t latest;
    charge_diag_regs_t regs;
    charge_diag_sample_t events[DIAG_EVENT_LIMIT];
    size_t next_event;
    size_t event_count;
} charge_diag_state_t;

static portMUX_TYPE diag_lock = portMUX_INITIALIZER_UNLOCKED;
static charge_diag_state_t diag_state;

static bool field_changed(int16_t previous, int16_t current, uint16_t mask)
{
    if (previous < 0 || current < 0)
        return previous != current;
    return ((previous ^ current) & mask) != 0;
}

static bool status_changed(const charge_diag_sample_t *a, const charge_diag_sample_t *b)
{
    if (a->link != b->link || a->address != b->address)
        return true;
    if (b->link != CHARGE_DIAG_REGISTERS)
        return false;
    const uint16_t port_mask = DIAG_PORT_ONLINE | DIAG_PORT_FAST | DIAG_PROTOCOL_MASK;
    const uint16_t power_mask = DIAG_BUCK_ON | DIAG_C1_PATH | DIAG_A1_PATH | DIAG_A1_PRESENT;
    const uint16_t paths = DIAG_C1_PATH | DIAG_A1_PATH;
    bool path_active = (a->power_status >= 0 && (a->power_status & paths)) ||
                       (b->power_status >= 0 && (b->power_status & paths));
    bool voltage_crossed =
        (a->output_mv < CHARGE_DIAG_LOW_VOUT_MV) != (b->output_mv < CHARGE_DIAG_LOW_VOUT_MV);
    return (path_active && voltage_crossed) ||
           field_changed(a->c1_status, b->c1_status, port_mask) ||
           field_changed(a->a1_status, b->a1_status, port_mask) ||
           field_changed(a->power_status, b->power_status, power_mask) ||
           field_changed(a->pd_status, b->pd_status, DIAG_PD_READY | DIAG_PD_5A | DIAG_PD3) ||
           field_changed(a->cable_status, b->cable_status, DIAG_C1_EMARKER) ||
           a->fault0 != b->fault0 || a->fault1 != b->fault1 ||
           field_changed(a->fault2, b->fault2, DIAG_FAULT2_MASK);
}

charge_path_t charge_diag_path(bool type_c, int16_t power, int16_t a1_status)
{
    (void)a1_status;
    if (power < 0)
        return CHARGE_PATH_UNKNOWN;
    uint16_t path = type_c ? DIAG_C1_PATH : DIAG_A1_PATH;
    // 0x86 在异常锁存后不再刷新，0x87 bit0 在 A1 带载时也可能为 0。
    // 通路位打开就发布这口的母线电压和电流。
    if ((power & DIAG_BUCK_ON) && (power & path))
        return CHARGE_PATH_ON;
    return CHARGE_PATH_OFF;
}

void charge_diag_registers(const charge_diag_regs_t *regs)
{
    portENTER_CRITICAL(&diag_lock);
    diag_state.regs = *regs;
    portEXIT_CRITICAL(&diag_lock);
}

void charge_diag_record(const charge_diag_sample_t *sample)
{
    portENTER_CRITICAL(&diag_lock);
    if (status_changed(&diag_state.latest, sample)) {
        diag_state.events[diag_state.next_event] = *sample;
        diag_state.next_event = (diag_state.next_event + 1U) % DIAG_EVENT_LIMIT;
        if (diag_state.event_count < DIAG_EVENT_LIMIT)
            diag_state.event_count++;
    }
    if (sample->link != CHARGE_DIAG_REGISTERS || sample->address != diag_state.regs.address)
        diag_state.regs.address = 0;
    diag_state.latest = *sample;
    portEXIT_CRITICAL(&diag_lock);
}

static const char *flag_text(int16_t value, uint16_t mask, const char *set, const char *clear)
{
    if (value < 0)
        return "未读到";
    return (value & mask) ? set : clear;
}

static const char *protocol_text(int16_t status)
{
    // 协议编号来自 SW356xIICSlave V2.1.1 的 0x85/0x86[5:1]。
    static const char *const names[] = {
        "无快充协议",    "QC 2.0",      "QC 3.0",     "QC 3+",    "SFCP",
        "AFC",           "FCP",         "SCP",        "VOOC 1.0", "VOOC 4.0",
        "SuperVOOC 2.0", "TFCP",        "UFCS",       "PE 1.0",   "PE 2.0",
        "PD 固定 5 V",   "PD 固定高压", "PD SPR AVS", "PD PPS",   "PD EPR 固定高压",
        "PD EPR AVS",
    };
    if (status < 0)
        return "协议未读到";
    if (!(status & DIAG_PORT_ONLINE))
        return "离线";
    size_t protocol = ((uint16_t)status & DIAG_PROTOCOL_MASK) >> DIAG_PROTOCOL_SHIFT;
    if (protocol == 0 && (status & DIAG_PORT_FAST))
        return "快充（协议未上报）";
    return protocol < sizeof(names) / sizeof(names[0]) ? names[protocol] : "未知协议";
}

const char *charge_diag_port_label(uint8_t address, bool type_c)
{
    // 屏幕沿用最近的诊断采样，不在显示任务里访问 I²C。
    portENTER_CRITICAL(&diag_lock);
    charge_diag_sample_t sample = diag_state.latest;
    portEXIT_CRITICAL(&diag_lock);
    int16_t status = type_c ? sample.c1_status : sample.a1_status;
    uint16_t path = type_c ? DIAG_C1_PATH : DIAG_A1_PATH;
    if (sample.link != CHARGE_DIAG_REGISTERS || sample.address != address ||
        sample.power_status < 0 || !(sample.power_status & path) || status < 0 ||
        !(status & DIAG_PORT_ONLINE))
        return NULL;

    enum { SUPER_VOOC_2 = 10U, PD_FIXED_5V = 15U };
    static const char *const pd_labels[] = {"PD 5V", "PD", "SPR AVS", "PPS", "PD EPR", "EPR AVS"};
    uint16_t protocol = ((uint16_t)status & DIAG_PROTOCOL_MASK) >> DIAG_PROTOCOL_SHIFT;
    if (protocol == 0 || protocol >= PD_FIXED_5V + sizeof(pd_labels) / sizeof(pd_labels[0]))
        return NULL;
    if (protocol == SUPER_VOOC_2)
        return "SVOOC";
    // 固定电压档与协议版本是两个字段，未就绪时不猜测版本。
    if (type_c && (protocol == PD_FIXED_5V || protocol == PD_FIXED_5V + 1U) &&
        sample.pd_status >= 0 && (sample.pd_status & DIAG_PD_READY) &&
        (sample.pd_status & DIAG_PD3))
        return "PD3";
    if (protocol >= PD_FIXED_5V)
        return pd_labels[protocol - PD_FIXED_5V];
    return protocol_text(status);
}

static void format_faults(const charge_diag_sample_t *s, char *text, size_t size)
{
    // 按 0x89–0x8B 从 bit0 到 bit7 排列。保护位可能锁存，读取时不清除。
    static const char *const faults[][8] = {
        {"LPS", "DM OVP", "DP OVP", "CC2 OVP", "CC1 OVP", "VCONN2 OCP", "VCONN1 OCP",
         "DIE OTP（过温保护）"},
        {"VOUT SCP", "VOUT Slow OVP", "VOUT Fast OVP", "VIN UVLO", "VIN OVP",
         "VOUT UVP（输出欠压）", "DIE Warn（温度预警）", "DM2 Weak Short"},
        {"DP2 Weak Short", "DM1 Weak Short", "DP1 Weak Short"},
    };
    const int16_t registers[] = {s->fault0, s->fault1, s->fault2};
    size_t used = 0;
    bool incomplete = false;
    for (size_t reg = 0; reg < sizeof(registers) / sizeof(registers[0]); reg++) {
        if (registers[reg] < 0) {
            incomplete = true;
            continue;
        }
        for (size_t bit = 0; bit < sizeof(faults[reg]) / sizeof(faults[reg][0]); bit++) {
            if (!(registers[reg] & (1U << bit)) || !faults[reg][bit])
                continue;
            int n = snprintf(text + used, size - used, "%s%s", used ? " / " : "", faults[reg][bit]);
            if (n < 0 || (size_t)n >= size - used)
                return;
            used += (size_t)n;
        }
    }
    if (incomplete || !used)
        snprintf(text + used, size - used, "%s%s", used ? " / " : "",
                 incomplete ? "保护寄存器未读全" : "未见保护标志");
}

static const char *link_text(char *text, size_t size, const charge_diag_sample_t *s)
{
    switch (s->link) {
    case CHARGE_DIAG_REGISTERS:
        snprintf(text, size, "SW3566 I²C 0x%02X", (unsigned)s->address);
        return text;
    case CHARGE_DIAG_TELEMETRY:
        return "当前只有旧版遥测数据，诊断寄存器不可用";
    case CHARGE_DIAG_UNAVAILABLE:
        return "未读到有效的 SW3566 寄存器帧";
    default:
        return "等待 SW3566 采样";
    }
}

static void format_milli(char *text, size_t size, int32_t value, const char *units)
{
    if (value < 0)
        snprintf(text, size, "未读到");
    else
        snprintf(text, size, "%.2f %s", (double)value / DIAG_MILLI_PER_UNIT, units);
}

static bool add_port_line(status_stream_t *lines, const char *port, int16_t status, int16_t power,
                          uint16_t path, uint16_t dpdm, uint16_t ma)
{
    char line[DIAG_LINE_BYTES];
    const char *path_text = flag_text(power, path, "开启", "关闭");
    const char *dpdm_text = flag_text(power, dpdm, "短接", "未短接");
    snprintf(line, sizeof(line), "%s · %s · 通路 %s · ADC %u mA · D+/D− %s", port,
             protocol_text(status), path_text, (unsigned)ma, dpdm_text);
    return status_text(lines, NULL, line);
}

static bool add_summary(status_stream_t *lines, const charge_diag_sample_t *s)
{
    char line[DIAG_LINE_BYTES];
    char vin[DIAG_VALUE_TEXT_BYTES], requested_v[DIAG_VALUE_TEXT_BYTES];
    char requested_i[DIAG_VALUE_TEXT_BYTES], faults[DIAG_FAULT_TEXT_BYTES];
    const char *ready = flag_text(s->pd_status, DIAG_PD_READY, "是", "否");
    format_milli(vin, sizeof(vin), s->input_mv, "V");
    snprintf(line, sizeof(line), "VIN %s · 共用 VOUT %.2f V · BUCK %s", vin,
             (double)s->output_mv / DIAG_MILLI_PER_UNIT,
             flag_text(s->power_status, DIAG_BUCK_ON, "开启", "关闭"));
    if (!status_text(lines, NULL, line) ||
        !add_port_line(lines, "C1", s->c1_status, s->power_status, DIAG_C1_PATH, DIAG_C1_DPDM,
                       s->c1_ma) ||
        !add_port_line(lines, "A1", s->a1_status, s->power_status, DIAG_A1_PATH, DIAG_A1_DPDM,
                       s->a1_ma))
        return false;

    if (s->pd_status >= 0 && (s->pd_status & DIAG_PD_READY)) {
        format_milli(requested_v, sizeof(requested_v), s->request_mv, "V");
        format_milli(requested_i, sizeof(requested_i), s->request_ma, "A");
        const char *version = (s->pd_status & DIAG_PD3) ? "PD3" : "PD";
        snprintf(line, sizeof(line), "%s · PD Ready %s · 请求 %s / %s", version, ready, requested_v,
                 requested_i);
    } else {
        snprintf(line, sizeof(line), "PD Ready %s", ready);
    }
    if (!status_text(lines, NULL, line))
        return false;

    snprintf(line, sizeof(line), "C1 线材 · E-Marker %s · 5 A %s · 小米 Type-C %s",
             flag_text(s->cable_status, DIAG_C1_EMARKER, "已识别", "未识别"),
             flag_text(s->pd_status, DIAG_PD_5A, "已识别", "未识别"),
             flag_text(s->cable_status, DIAG_XIAOMI_CABLE, "已识别", "未识别"));
    if (!status_text(lines, NULL, line))
        return false;

    snprintf(line, sizeof(line), "PD 认证模式 %s · UFCS PPS 0 / 1 / 2：%s / %s / %s",
             flag_text(s->pd_cert_config, DIAG_PD_CERT, "开", "关"),
             flag_text(s->ufcs_config, DIAG_UFCS0, "开", "关"),
             flag_text(s->ufcs_config, DIAG_UFCS1, "开", "关"),
             flag_text(s->ufcs_config, DIAG_UFCS2, "开", "关"));
    if (!status_text(lines, NULL, line))
        return false;

    format_faults(s, faults, sizeof(faults));
    snprintf(line, sizeof(line), "保护标志 · %s", faults);
    return status_text(lines, NULL, line);
}

static const char *hex_byte(char text[4], int16_t value)
{
    if (value < 0 || value > UINT8_MAX)
        return "--";
    return snprintf(text, 4, "%02X", (unsigned)value) == 2 ? text : "--";
}

static bool add_registers(status_stream_t *lines, const charge_diag_sample_t *s,
                          const charge_diag_regs_t *r)
{
    char line[256];
    char hex[11][4];
    int n = snprintf(line, sizeof(line),
                     "A1 检测 %s · 0x85/86/87/88/8D = %s %s %s %s %s · 0x89/8A/8B = %s %s %s",
                     flag_text(s->power_status, DIAG_A1_PRESENT, "有", "无"),
                     hex_byte(hex[0], s->c1_status), hex_byte(hex[1], s->a1_status),
                     hex_byte(hex[2], s->power_status), hex_byte(hex[3], s->pd_status),
                     hex_byte(hex[4], s->cable_status), hex_byte(hex[5], s->fault0),
                     hex_byte(hex[6], s->fault1), hex_byte(hex[7], s->fault2));
    if (n < 0 || (size_t)n >= sizeof(line) || !status_text(lines, NULL, line))
        return false;
    if (r->address != s->address)
        return true;

    enum {
        FINE = 0x80U,
        HIGH_SHIFT = 6U,
        ENABLE_20V = 0x10U,
        ENABLE_28V = 1U,
        VCONN = 0x20U,
        READ_CABLE = 4U,
        IGNORE_CABLE = 2U,
        OFFSET_SHIFT = 2U,
        OFFSET_MASK = 3U,
    };
    char limit[32] = "未读到", bias[24] = "未读到", watts[20] = "未读到";
    bool fine = r->precision >= 0 && (r->precision & FINE);
    if (r->profiles >= 0 && !(r->profiles & ENABLE_20V)) {
        snprintf(limit, sizeof(limit), "未启用");
    } else if (r->profiles >= 0 && r->precision >= 0 && r->current20 >= 0 &&
               (!fine || r->high20 >= 0)) {
        unsigned code = (unsigned)r->current20;
        if (fine)
            code |= ((unsigned)r->high20 >> HIGH_SHIFT) << 8U;
        snprintf(limit, sizeof(limit), "%u mA", code * (fine ? 10U : 50U));
    }
    if (r->bias >= 0)
        snprintf(bias, sizeof(bias), "%u mA",
                 300U + 50U * ((r->bias >> OFFSET_SHIFT) & OFFSET_MASK));
    if (r->max_w >= 0)
        snprintf(watts, sizeof(watts), "%u W", (unsigned)r->max_w);
    n = snprintf(line, sizeof(line),
                 "芯片回读 · 20 V 配置 %s · 28 V 档 %s · PD 功率配置 %s · 固定档电流偏置 %s", limit,
                 flag_text(r->profiles, ENABLE_28V, "开", "关"), watts, bias);
    if (n < 0 || (size_t)n >= sizeof(line) || !status_text(lines, NULL, line))
        return false;
    n = snprintf(line, sizeof(line),
                 "VCONN %s · 读取 E-Marker %s · 忽略线缆 %s · 输出欠压 %s · 短路 %s",
                 flag_text(r->typec, VCONN, "开", "关"),
                 flag_text(s->pd_cert_config, READ_CABLE, "开", "关"),
                 flag_text(s->pd_cert_config, IGNORE_CABLE, "是", "否"),
                 flag_text(r->protection, 0x40U, "3.1 V", "设定值的 70%"),
                 flag_text(r->protection, 0x80U, "2.7 V", "3.0 V"));
    if (n < 0 || (size_t)n >= sizeof(line) || !status_text(lines, NULL, line))
        return false;
    n = snprintf(line, sizeof(line),
                 "0x01/04/26/27/28 = %s %s %s %s %s · 0x31/3C/4A/4E/66/72 = %s %s %s %s %s %s",
                 hex_byte(hex[0], r->mode), hex_byte(hex[1], r->max_w), hex_byte(hex[2], r->typec),
                 hex_byte(hex[3], r->bias), hex_byte(hex[4], s->pd_cert_config),
                 hex_byte(hex[5], r->profiles), hex_byte(hex[6], r->current20),
                 hex_byte(hex[7], r->precision), hex_byte(hex[8], r->high20),
                 hex_byte(hex[9], r->protection), hex_byte(hex[10], r->mos));
    return n > 0 && (size_t)n < sizeof(line) && status_text(lines, NULL, line);
}

static bool add_event(status_stream_t *events, const charge_diag_sample_t *s)
{
    char line[DIAG_LINE_BYTES];
    char state[DIAG_VALUE_TEXT_BYTES], faults[DIAG_FAULT_TEXT_BYTES];
    uint32_t seconds = s->uptime_ms / DIAG_MS_PER_SECOND;
    uint32_t ms = s->uptime_ms % DIAG_MS_PER_SECOND;
    if (s->link != CHARGE_DIAG_REGISTERS) {
        snprintf(line, sizeof(line), "+%" PRIu32 ".%03" PRIu32 " s · %s", seconds, ms,
                 link_text(state, sizeof(state), s));
    } else {
        format_faults(s, faults, sizeof(faults));
        snprintf(line, sizeof(line),
                 "+%" PRIu32 ".%03" PRIu32 " s · 0x%02X · C1 %s/%s · A1 %s/%s · BUCK %s · "
                 "PD Ready %s · VOUT %.2f V · %s",
                 seconds, ms, (unsigned)s->address, protocol_text(s->c1_status),
                 flag_text(s->power_status, DIAG_C1_PATH, "通", "断"), protocol_text(s->a1_status),
                 flag_text(s->power_status, DIAG_A1_PATH, "通", "断"),
                 flag_text(s->power_status, DIAG_BUCK_ON, "开", "关"),
                 flag_text(s->pd_status, DIAG_PD_READY, "是", "否"),
                 (double)s->output_mv / DIAG_MILLI_PER_UNIT, faults);
    }
    return status_text(events, NULL, line);
}

// 避免实时诊断快照与历史记录格式化缓冲区同时占用 USB / HTTP 任务栈。
static __attribute__((noinline)) bool add_live_diagnostics(status_stream_t *out)
{
    charge_diag_state_t snapshot;
    // HTTP 和 USB 共用此入口。只在临界区复制固定大小的数据。
    portENTER_CRITICAL(&diag_lock);
    snapshot = diag_state;
    portEXIT_CRITICAL(&diag_lock);

    char state[DIAG_VALUE_TEXT_BYTES];
    const charge_diag_sample_t *latest = &snapshot.latest;
    if (!status_text(out, "status", link_text(state, sizeof(state), latest)) ||
        !status_array(out, "summary"))
        return false;
    if (latest->link == CHARGE_DIAG_REGISTERS &&
        (!add_summary(out, latest) || !add_registers(out, latest, &snapshot.regs)))
        return false;
    if (!status_end(out) || !status_array(out, "events"))
        return false;
    for (size_t i = 0; i < snapshot.event_count; i++) {
        size_t index = (snapshot.next_event + DIAG_EVENT_LIMIT - 1U - i) % DIAG_EVENT_LIMIT;
        if (!add_event(out, &snapshot.events[index]))
            return false;
    }
    return status_end(out);
}

bool charge_diag_add_status(status_stream_t *out)
{
    return status_object(out, "chargeDiagnostics") && add_live_diagnostics(out) &&
           charge_log_json(out) && status_end(out);
}
