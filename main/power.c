/* 充电芯片位于 TCA9544A 下游。SW3566 读寄存器是一次组合传输的 3 字节帧，
 * 帧格式与 V16-1.5 固件一致。兼容采用 0x88 CRC 遥测帧的版本。
 * SW3566 寄存器帧提供两路电流。只有板上没有复用器时才使用旧板 INA226 路径。 */
#include "station.h"
#include "accessories.h"
#include "charge_diagnostics.h"
#include "charge_log.h"
#include "charge_session.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define MUX_ADDR 0x70
#define SW3526_ADDR 0x3C
#define SW_REG_VERSION 0x01
#define SW_REG_VOUT_H 0x03
#define SW_REG_VOUT_L 0x04
#define SW_REG_PROTO 0x06
#define SW_REG_FAULT 0x0B
#define SW_REG_ILIM 0x05
#define SW_REG_IOUT 0x33
#define SW3566_REG_TELEM 0x88

enum {
    SW3526_FIRST_CHANNEL = 1U,
    SW3526_VERSION_MASK = 0x03U,
    SW3526_VERSION = 0x02U,
    SW3526_LEGACY_ID = 0x11U,
    SW3526_BOOT_SAMPLES = 4U,
    SW3526_REG_STATE = 0x07U,
    SW3526_PORT_OPEN = 1U << 1U,
    SW3526_REG_UNLOCK = 0x12U,
    SW3526_REG_POWER_W = 0x68U,
    SW3526_POWER_MASK = 0x7fU,
    SW3526_POWER_MAX_W = 71U,
    SW3526_REG_CC = 0x69U,
    SW3526_CC_ATTACHED = 0x30U,
    SW3526_REG_POWER_CFG = 0xa7U,
    SW3526_POWER_CODE_MASK = 0x3fU,
    SW3526_REG_SOURCE = 0xabU,
    SW3526_SOURCE_REGISTER = 1U << 2U,
    SW3526_FAST_ACTIVE = 1U << 7U,
    SW3526_FAULT_MASK = 0x17U,
    SW3526_POLL_US = 500000,
    SW3526_IDLE_CHECKS = 3U,
    SW3526_WRITE_TIMEOUT_MS = 50,
    SW3566_MUX_CHANNEL = 0,
    SW3566_ADDR_BOARD = 0x43U,
    SW3566_ADDR_FALLBACK = 0x45U,
    SW3566_REG_MODE = 0x01U,
    SW3566_MODE_ENABLE = 0x01U,
    SW3566_MODE_MASK = 0xe0U,
    SW3566_MODE_AC = 0x60U,
    SW3566_CONFIG_SETTLE_MS = 50U,
    SW3566_REG_PROTOCOLS = 0x02U,
    SW3566_REG_LEGACY_PROTOCOLS = 0x03U,
    SW3566_REG_PD_MAX_W = 0x04U,
    SW3566_REG_PD_VERSION = 0x05U,
    SW3566_REG_TYPEC = 0x26U,
    SW3566_REG_BIAS = 0x27U,
    SW3566_REG_PD_20V_CURRENT = 0x3cU,
    SW3566_REG_PROTECTION = 0x66U,
    SW3566_REG_HSMOS = 0x72U,
    SW3566_REG_PD_CERT_CONFIG = 0x28U,
    SW3566_REG_UFCS_CONFIG = 0x50U,
    SW3566_PROTOCOL_PD_ENABLE = 1U << 7U,
    SW3566_REG_PD_FLAGS = 0x30U,
    SW3566_PD_EPR_MODE = 1U << 3U,
    SW3566_REG_PD_PROFILES = 0x31U,
    SW3566_REG_PD_PROFILES2 = 0x32U,
    SW3566_PD_AVS0_ENABLE = 1U << 7U,
    SW3566_DUAL_MASK = 0x1eU,
    SW3566_C1_SHIFT = 3U,
    SW3566_A1_SHIFT = 1U,
    SW3566_REG_PD_CONFIG4 = 0x4aU,
    SW3566_PD_HIGH_PRECISION = 1U << 7U,
    SW3566_PD_SPR_AVS_ENABLE = 1U << 6U,
    SW3566_REG_PD_CURRENT_HIGH = 0x4dU,
    SW3566_REG_PD_CURRENT_HIGH2 = 0x4eU,
    SW3566_PD_20V_HIGH_MASK = 0xc0U,
    SW3566_PD_HIGH_SHIFT = 6U,
    SW3566_PD_HIGH_BITS = 2U,
    SW3566_PD_CURRENT_BITS_PER_BYTE = 8U,
    SW3566_PD_CURRENT_FINE_MA = 10U,
    SW3566_PD_CC1_ATTACHED = 1U << 7U,
    SW3566_PD_CC2_ATTACHED = 1U << 5U,
    SW3566_A_LOAD_PRESENT = 1U,
    SW3566_IDLE_CURRENT_MA = 100U,
    SW3566_IDLE_CHECKS = 3U,
    SW3566_CONFIG_POLL_US = 500000,
    SW3566_AVAILABILITY_US = 3000000,
    SW3566_REG_PD_COMMAND = 0x70U,
    SW3566_PD_RESEND_CAPABILITIES = 1U << 6U,
    SW3566_REG_VOUT_HIGH = 0x92U,
    SW3566_REG_IOUT1_HIGH = 0x94U,
    SW3566_REG_IOUT2_HIGH = 0x96U,
    SW3566_REG_VIN_HIGH = 0x98U,
    SW3566_REG_DIE_HIGH = 0x9aU,
    SW3566_REG_PORT1_STATUS = 0x85U,
    SW3566_REG_PORT2_STATUS = 0x86U,
    SW3566_REG_POWER_STATUS = 0x87U,
    SW3566_PORT1_PATH_ON = 1U << 6U,
    SW3566_PORT2_PATH_ON = 1U << 5U,
    SW3566_BUCK_ON = 1U << 7U,
    SW3566_REG_PD_STATUS = 0x88U,
    SW3566_REG_FAULT0 = 0x89U,
    SW3566_REG_FAULT1 = 0x8aU,
    SW3566_REG_FAULT2 = 0x8bU,
    SW3566_REG_CABLE_STATUS = 0x8dU,
    SW3566_REG_PD_REQUEST_MV_HIGH = 0x9cU,
    SW3566_REG_PD_REQUEST_MA_HIGH = 0x9eU,
    SW3566_REGISTER_FRAME_BYTES = 3U,
    SW3566_REGISTER_VALUE_INDEX = 1U,
    SW3566_REGISTER_ATTEMPTS = 3,
    SW3566_REGISTER_GAP_US = 200U,
    SW3566_ADC_READ_ATTEMPTS = 2U,
    SW3566_REGISTER_TIMEOUT_MS = 30,
    SW3566_REGISTER_SCL_WAIT_US = 2000U,
    SW3566_V16_SETTLE_MS = 5U,
    SW3566_REG_VDM = 0x06U,
    SW3566_REG_SPR_AVS_LO_CURRENT = 0x4bU,
    SW3566_REG_SPR_AVS_HI_CURRENT = 0x4cU,
    SW3566_SPR_AVS_5A = 0xfaU,
    SW3566_REG_ADC = 0x78U,
    SW3566_ADC_ENABLE_DIE = 0x84U,
    SW3566_SELECTOR_SETTLE_US = 20U,
    SW3566_MAX_VOUT_MV = 36000U,
    SW3566_MAX_PORT_CURRENT_MA = 7500U,
    SW3566_MILLI_PER_UNIT = 1000U,
    SW3566_DIAG_PERIOD_US = 2000000,
    SW3566_READBACK_PAUSE_US = 5000000,
    POWER_SAMPLE_DELAY_MS = 100U,
    POWER_HIGH_DELAY_MS = 40U,
    SW3566_DIAG_MIN_PERIOD_US = 300000,
    SW3566_DIAG_READ_TIMEOUT_MS = 5,
    SW3566_DIAG_US_PER_MS = 1000U,
    SW3566_BULK_DATA_BYTES = 5U,
    SW3566_BULK_FRAME_BYTES = SW3566_BULK_DATA_BYTES + 1U,
};

typedef struct {
    uint8_t addr;
    bool register_frame;
} sw3566_candidate_t;

static const sw3566_candidate_t sw3566_candidates[] = {
    {SW3566_ADDR_BOARD, true},
    {SW3566_ADDR_FALLBACK, true},
    {SW3526_ADDR, false},
    {0x3DU, false},
    {0x3EU, false},
    {0x3FU, false},
};
enum { SW3566_CANDIDATE_COUNT = sizeof(sw3566_candidates) / sizeof(sw3566_candidates[0]) };

static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t mux;
static i2c_master_dev_handle_t sw3526;
static i2c_master_dev_handle_t sw3566_devs[SW3566_CANDIDATE_COUNT];
static size_t sw3566_preferred;
static int64_t sw3566_last_seen_us;
static int64_t sw3566_diag_last_response_us;
static int64_t sw3566_diag_sample_us;
static i2c_master_dev_handle_t ina_devs[4];
static const uint8_t ina_addrs[] = {0x43, 0x42, 0x41, 0x40};
static const float ina_max[] = {3.5f, 3.5f, 7.0f, 6.0f};
static float ina_lsb[4];
static bool use_chargers;
static bool attach_chargers(void);
static void note_i2c_once(void);

static void set_proto(station_port_t *port, const char *text)
{
    snprintf(port->proto, sizeof(port->proto), "%s", text ? text : "");
}
static bool select_channel(int channel)
{
    uint8_t cmd = (uint8_t)(0x04 | (channel & 3));
    if (i2c_master_transmit(mux, &cmd, 1, 50) != ESP_OK)
        return false;
    esp_rom_delay_us(80);
    return true;
}
static bool read_byte(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *value)
{
    return i2c_master_transmit_receive(dev, &reg, 1, value, 1, 50) == ESP_OK;
}
static bool read_bytes(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *buf, size_t n)
{
    return i2c_master_transmit_receive(dev, &reg, 1, buf, n, 50) == ESP_OK;
}
static uint8_t crc8(const uint8_t *buf, int len)
{
    uint8_t crc = 0;
    for (int i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int bit = 0; bit < 8; bit++)
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
    }
    return crc;
}
static const char *sw3526_proto(uint8_t raw, uint8_t fault)
{
    if (fault & 0x01)
        return "短路";
    if (fault & 0x02)
        return "过温";
    if (fault & 0x10)
        return "输入过压";
    if ((raw & 0x80) == 0)
        return "待机";
    switch (raw & 0x0f) {
    case 1:
        return "QC2";
    case 2:
        return "QC3";
    case 3:
        return "FCP";
    case 4:
        return "SCP";
    case 5:
        return (raw & 0x30) == 0x20 ? "PD3" : (raw & 0x30) == 0x10 ? "PD2" : "PD";
    case 6:
        return "PPS";
    case 7:
        return "PE1.1";
    case 8:
        return "PE2";
    case 9:
        return "VOOC";
    case 10:
        return "SFCP";
    case 11:
        return "AFC";
    default:
        return "在线";
    }
}
typedef struct {
    double voltage, current, power;
    int count;
    station_port_t last, good;
    bool have, have_good;
} sample_acc_t;
static void take_sample(sample_acc_t *acc, station_port_t *port, charge_session_t *session,
                        int64_t now, uint16_t timeout)
{
    charge_session_update(session, port->valid, port->current, port->power, now, timeout);
    acc->last = *port;
    acc->have = true;
    if (!port->valid || !isfinite(port->voltage) || !isfinite(port->current) ||
        !isfinite(port->power))
        return;
    acc->voltage += port->voltage;
    acc->current += port->current;
    acc->power += port->power;
    acc->count++;
    acc->good = *port;
    acc->have_good = true;
}
static void flush_average(int index, sample_acc_t *acc, charge_session_t *session)
{
    station_port_t port;
    if (!acc->have)
        return;
    port = acc->have_good ? acc->good : acc->last;
    if (acc->count > 0) {
        port.voltage = (float)(acc->voltage / acc->count);
        port.current = (float)(acc->current / acc->count);
        port.power = (float)(acc->power / acc->count);
        port.valid = true;
    }
    port.connected = port.valid && port.current >= CHARGE_CURRENT_THRESHOLD_A;
    if (index < 2 && station_port_loaded(&port) && !strcmp(port.proto, "SW3566")) {
        const char *label = charge_diag_port_label(port.address, index == 0);
        if (label)
            set_proto(&port, label);
    }
    port.charge_mah = session->charge_mah;
    port.energy_wh = session->energy_wh;
    port.seconds = session->seconds;
    station_update_port(index, &port);
    memset(acc, 0, sizeof(*acc));
}
static bool read_telem(i2c_master_dev_handle_t dev, uint8_t *packet)
{
    uint8_t reg = SW3566_REG_TELEM;
    if (i2c_master_transmit(dev, &reg, 1, SW3566_REGISTER_TIMEOUT_MS) == ESP_OK) {
        esp_rom_delay_us(SW3566_SELECTOR_SETTLE_US);
        if (i2c_master_receive(dev, packet, SW3566_BULK_FRAME_BYTES, SW3566_REGISTER_TIMEOUT_MS) == ESP_OK &&
            crc8(packet, SW3566_BULK_DATA_BYTES) == packet[SW3566_BULK_DATA_BYTES])
            return true;
    }
    return read_bytes(dev, reg, packet, SW3566_BULK_FRAME_BYTES) &&
           crc8(packet, SW3566_BULK_DATA_BYTES) == packet[SW3566_BULK_DATA_BYTES];
}

static esp_err_t read_sw3566_frame(size_t index, uint8_t reg,
                                  uint8_t frame[SW3566_REGISTER_FRAME_BYTES], int timeout_ms)
{
    esp_rom_delay_us(SW3566_REGISTER_GAP_US);
    return i2c_master_transmit_receive(sw3566_devs[index], &reg, 1, frame,
                                       SW3566_REGISTER_FRAME_BYTES, timeout_ms);
}

static bool valid_sw3566_frame(uint8_t reg, const uint8_t frame[SW3566_REGISTER_FRAME_BYTES])
{
    return frame[0] == reg && (uint8_t)(frame[0] + frame[1] + frame[2]) == UINT8_MAX;
}

static bool read_sw3566_register(size_t index, uint8_t reg, uint8_t *value, bool report)
{
    static int raw_logs;
    uint8_t frame[SW3566_REGISTER_FRAME_BYTES] = {0};
    esp_err_t err = ESP_FAIL;
    /* V16 先空等 200 微秒，再一次写寄存器号并读回 3 字节，失败重试 3 次。
     * 第 1 字节是寄存器号，第 2 字节是值，三字节之和为 0xFF。 */
    for (int attempt = 0; attempt < SW3566_REGISTER_ATTEMPTS; attempt++) {
        err = read_sw3566_frame(index, reg, frame, SW3566_REGISTER_TIMEOUT_MS);
        if (err == ESP_OK && valid_sw3566_frame(reg, frame)) {
            if (report) {
                ESP_LOGI("CHARGE", "SW3566 0x%02x reg 0x%02x read: %02x %02x %02x",
                         sw3566_candidates[index].addr, reg, frame[0], frame[1], frame[2]);
            }
            *value = frame[SW3566_REGISTER_VALUE_INDEX];
            return true;
        }
    }
    if (report || raw_logs < 8) {
        if (!report)
            raw_logs++;
        ESP_LOGW("CHARGE", "SW3566 0x%02x reg 0x%02x frame %02x %02x %02x (%s)",
                 sw3566_candidates[index].addr, reg, frame[0], frame[1], frame[2],
                 esp_err_to_name(err));
    }
    return false;
}

static bool write_sw3566_register(size_t index, uint8_t reg, uint8_t value)
{
    const uint8_t command[] = {reg, value};
    esp_err_t err = i2c_master_transmit(sw3566_devs[index], command, sizeof(command),
                                        SW3566_REGISTER_TIMEOUT_MS);
    if (err != ESP_OK) {
        ESP_LOGW("CHARGE", "SW3566 reg 0x%02x write 0x%02x failed: %s", reg, value,
                 esp_err_to_name(err));
        return false;
    }
    return true;
}

static bool write_sw3566_config(size_t index, uint8_t reg, uint8_t value)
{
    if (!write_sw3566_register(index, reg, value))
        return false;
    vTaskDelay(pdMS_TO_TICKS(SW3566_CONFIG_SETTLE_MS));

    uint8_t readback;
    if (!read_sw3566_register(index, reg, &readback, false)) {
        ESP_LOGW("CHARGE", "SW3566 reg 0x%02x readback failed after write 0x%02x", reg, value);
        return false;
    }
    if (readback != value) {
        ESP_LOGW("CHARGE", "SW3566 reg 0x%02x requested 0x%02x, readback 0x%02x", reg, value, readback);
        return false;
    }
    return true;
}

typedef struct {
    uint8_t reg;
    uint8_t mask;
    uint8_t desired;
    uint8_t original;
} sw3566_config_reg_t;

static bool apply_sw3566_regs(size_t index, const sw3566_config_reg_t *regs, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        const uint8_t original = regs[i].original;
        const uint8_t desired = (uint8_t)((original & ~regs[i].mask) | (regs[i].desired & regs[i].mask));
        if (original == desired)
            continue;
        if (write_sw3566_config(index, regs[i].reg, desired))
            continue;
        /* 回读失败时该次写入也可能生效，所以一并尝试恢复。 */
        for (size_t rollback = i + 1; rollback > 0; rollback--) {
            const sw3566_config_reg_t *entry = &regs[rollback - 1];
            if ((entry->original & entry->mask) != (entry->desired & entry->mask) &&
                !write_sw3566_config(index, entry->reg, entry->original))
                ESP_LOGW("CHARGE", "SW3566 restore reg 0x%02x failed", entry->reg);
        }
        return false;
    }
    return true;
}

static bool configure_sw3566_profile(size_t index, const station_charge_config_t *config)
{
    uint8_t config4;
    if (!read_sw3566_register(index, SW3566_REG_PD_CONFIG4, &config4, false))
        return false;
    bool fine = (config4 & SW3566_PD_HIGH_PRECISION) != 0;
    int c1 = station_dual_code(config->dual_ma[DUAL_C1]);
    int a1 = station_dual_code(config->dual_ma[DUAL_A1]);
    if (c1 < 0 || a1 < 0)
        return false;
    uint8_t dual = (uint8_t)((c1 << SW3566_C1_SHIFT) | (a1 << SW3566_A1_SHIFT));
    static const uint8_t current_regs[PD_CURRENT_COUNT] = {
        0x34U, 0x36U, 0x38U, 0x3aU, SW3566_REG_PD_20V_CURRENT, 0x3fU, 0x42U, 0x45U};
    sw3566_config_reg_t base[] = {
        {SW3566_REG_MODE, SW3566_DUAL_MASK, dual, 0},
        {SW3566_REG_PROTOCOLS, CHARGE_PROTOCOL_MASK, config->protocols, 0},
        {SW3566_REG_LEGACY_PROTOCOLS, CHARGE_LEGACY_MASK, config->legacy_protocols, 0},
        {SW3566_REG_PD_VERSION, UINT8_MAX, config->pd_version, 0},
        {SW3566_REG_PD_PROFILES, UINT8_MAX, config->pd_profiles, 0},
        {SW3566_REG_PD_PROFILES2, SW3566_PD_AVS0_ENABLE, 0, 0},
        {SW3566_REG_PD_FLAGS, SW3566_PD_EPR_MODE, 0, 0},
        {SW3566_REG_PD_CONFIG4, SW3566_PD_SPR_AVS_ENABLE, SW3566_PD_SPR_AVS_ENABLE, 0},
    };
    enum { BASE_COUNT = sizeof(base) / sizeof(base[0]), HIGH_COUNT = 2U };
    sw3566_config_reg_t regs[BASE_COUNT + PD_CURRENT_COUNT + HIGH_COUNT];
    memcpy(regs, base, sizeof(base));
    size_t count = BASE_COUNT;
    uint8_t high = 0;
    uint8_t high20 = 0;
    for (size_t i = 0; i < PD_CURRENT_COUNT; ++i) {
        // 高精度只用于固定档，PPS 始终按 50 mA 编码。
        bool precise = fine && i <= PD_20V;
        uint16_t step_ma = precise ? SW3566_PD_CURRENT_FINE_MA : CHARGE_PD_STEP_MA;
        uint16_t code = config->pd_ma[i] / step_ma;
        regs[count++] = (sw3566_config_reg_t){current_regs[i], UINT8_MAX, (uint8_t)code, 0};
        if (!precise)
            continue;
        uint8_t upper = (uint8_t)(code >> SW3566_PD_CURRENT_BITS_PER_BYTE);
        if (i == PD_20V)
            high20 = (uint8_t)(upper << SW3566_PD_HIGH_SHIFT);
        else
            high |= (uint8_t)(upper << (SW3566_PD_HIGH_SHIFT - SW3566_PD_HIGH_BITS * i));
    }
    if (fine) {
        regs[count++] = (sw3566_config_reg_t){SW3566_REG_PD_CURRENT_HIGH, UINT8_MAX, high, 0};
        regs[count++] =
            (sw3566_config_reg_t){SW3566_REG_PD_CURRENT_HIGH2, SW3566_PD_20V_HIGH_MASK, high20, 0};
    }
    for (size_t i = 0; i < count; i++) {
        if (!read_sw3566_register(index, regs[i].reg, &regs[i].original, false))
            return false;
    }
    return apply_sw3566_regs(index, regs, count);
}

static bool enable_sw3566_ac(size_t index)
{
    // 更新双口限流后必须重新读 0x01，避免开启输出时覆盖新限流。
    uint8_t mode;
    if (!read_sw3566_register(index, SW3566_REG_MODE, &mode, false))
        return false;
    if (mode & SW3566_MODE_ENABLE)
        return (mode & SW3566_MODE_MASK) == SW3566_MODE_AC;

    /* 冷启动时保留双口限流位，先确认 A+C 模式再开输出。 */
    uint8_t ac_disabled = (uint8_t)((mode & ~SW3566_MODE_MASK) | SW3566_MODE_AC);
    if (mode != ac_disabled && !write_sw3566_config(index, SW3566_REG_MODE, ac_disabled))
        return false;
    uint8_t ac_enabled = (uint8_t)(ac_disabled | SW3566_MODE_ENABLE);
    if (!write_sw3566_config(index, SW3566_REG_MODE, ac_enabled))
        return false;
    ESP_LOGI("CHARGE", "SW3566 reg01 A+C enabled: 0x%02x -> 0x%02x", mode, ac_enabled);
    return true;
}

static station_charge_apply_t apply_sw3566_profile(size_t index, uint8_t mode, uint16_t iout1_ma,
                                                   uint16_t iout2_ma,
                                                   const station_charge_config_t *config)
{
    static uint8_t idle_checks;
    if (mode & SW3566_MODE_ENABLE) {
        if ((mode & SW3566_MODE_MASK) != SW3566_MODE_AC)
            return CHARGE_APPLY_ERROR;
        uint8_t pd_status;
        uint8_t power_status;
        if (!read_sw3566_register(index, SW3566_REG_PD_STATUS, &pd_status, false) ||
            !read_sw3566_register(index, SW3566_REG_POWER_STATUS, &power_status, false))
            return CHARGE_APPLY_ERROR;
        /* 异常后的端口协议状态可能锁存，改用 CC 状态和实际负载判断。 */
        if ((pd_status & (SW3566_PD_CC1_ATTACHED | SW3566_PD_CC2_ATTACHED)) ||
            (power_status & SW3566_A_LOAD_PRESENT) || iout1_ma >= SW3566_IDLE_CURRENT_MA ||
            iout2_ma >= SW3566_IDLE_CURRENT_MA) {
            idle_checks = 0;
            return CHARGE_APPLY_WAIT_UNPLUG;
        }
        if (++idle_checks < SW3566_IDLE_CHECKS)
            return CHARGE_APPLY_WAIT_UNPLUG;
    }

    idle_checks = 0;
    if (!configure_sw3566_profile(index, config) || !enable_sw3566_ac(index))
        return CHARGE_APPLY_ERROR;
    if ((config->protocols & SW3566_PROTOCOL_PD_ENABLE) &&
        !write_sw3566_register(index, SW3566_REG_PD_COMMAND, SW3566_PD_RESEND_CAPABILITIES))
        return CHARGE_APPLY_ERROR;
    ESP_LOGI("CHARGE", "SW3566 protocol settings verified: %02x/%02x PD profiles=%02x 5 V=%u mA",
             config->protocols, config->legacy_protocols, config->pd_profiles,
             config->pd_ma[PD_5V]);
    return CHARGE_APPLY_DONE;
}

static void service_sw3566_profile(size_t index, uint16_t iout1_ma, uint16_t iout2_ma,
                                   const station_snapshot_t *snapshot)
{
    int64_t now = esp_timer_get_time();
    sw3566_last_seen_us = now;
    if (!snapshot->charge_available)
        station_charge_available(true);

    static int64_t next_check_us;
    if (now < next_check_us)
        return;
    next_check_us = now + SW3566_CONFIG_POLL_US;
    uint8_t mode;
    if (!read_sw3566_register(index, SW3566_REG_MODE, &mode, false))
        return;
    if (snapshot->charge_apply == CHARGE_APPLY_ERROR ||
        (snapshot->charge_apply == CHARGE_APPLY_DONE && (mode & SW3566_MODE_ENABLE)))
        return;

    station_charge_apply_t result =
        apply_sw3566_profile(index, mode, iout1_ma, iout2_ma, &snapshot->charge_config);
    if (result != snapshot->charge_apply)
        station_charge_result(snapshot->charge_revision, result);
}

static bool read_sw3566_u16(size_t index, uint8_t high_reg, uint16_t *value, bool report)
{
    for (size_t attempt = 0; attempt < SW3566_ADC_READ_ATTEMPTS; attempt++) {
        uint8_t high;
        uint8_t low;
        uint8_t high_again;
        if (!read_sw3566_register(index, high_reg, &high, report) ||
            !read_sw3566_register(index, (uint8_t)(high_reg + 1), &low, report) ||
            !read_sw3566_register(index, high_reg, &high_again, false))
            return false;
        /* 高低字节分开读，ADC 越过 0xff 时需要重读整组。 */
        if (high == high_again) {
            *value = (uint16_t)((uint16_t)high << 8U) | low;
            return true;
        }
    }
    return false;
}

static void note_sw3566_config(size_t index)
{
    static const uint8_t regs[] = {SW3566_REG_MODE, 0x02U, 0x03U, 0x04U, 0x05U, 0x06U,
                                   0x17U, 0x18U, 0x19U, 0x30U, 0x31U, 0x32U, 0x33U, 0x34U,
                                   0x43U, 0x44U, 0x45U, 0x46U, 0x47U, 0x4aU, 0x4dU, 0x70U, 0x71U,
                                   0x77U, 0x78U};
    char line[sizeof(regs) * sizeof(" xx:xx")];
    size_t used = 0;
    line[0] = 0;
    for (size_t field = 0; field < sizeof(regs); field++) {
        uint8_t value;
        int written;
        if (read_sw3566_register(index, regs[field], &value, false)) {
            written = snprintf(line + used, sizeof(line) - used, " %02x:%02x", regs[field], value);
        } else {
            written = snprintf(line + used, sizeof(line) - used, " %02x:??", regs[field]);
        }
        if (written < 0 || (size_t)written >= sizeof(line) - used)
            break;
        used += (size_t)written;
    }
    ESP_LOGI("CHARGE", "SW3566 0x%02x config:%s", sw3566_candidates[index].addr, line);
}

static int16_t sw3566_diagnostic_byte(size_t index, uint8_t reg)
{
    uint8_t value;
    return read_sw3566_register(index, reg, &value, false) ? value : -1;
}

static int32_t sw3566_diagnostic_u16(size_t index, uint8_t high_reg)
{
    uint16_t value;
    return read_sw3566_u16(index, high_reg, &value, false) ? value : -1;
}

static int16_t read_sw3566_optional_status(size_t index, uint8_t reg)
{
    // 附加字段允许一次采集不全，避免设备不响应时重试拖慢各端口采样。
    uint8_t frame[SW3566_REGISTER_FRAME_BYTES];
    esp_err_t err = read_sw3566_frame(index, reg, frame, SW3566_DIAG_READ_TIMEOUT_MS);
    if (err != ESP_OK || !valid_sw3566_frame(reg, frame))
        return -1;
    return frame[SW3566_REGISTER_VALUE_INDEX];
}

static void poll_sw3566_settings(size_t index, const station_snapshot_t *snapshot)
{
    // 每轮仅加一次短读，避免在故障瞬间成批读取配置寄存器拖慢电压采样。
    static charge_diag_regs_t group;
    static size_t next;
    static uint32_t revision;
    static station_charge_apply_t apply;
    static int64_t resume_us, last_poll_us;
    uint8_t address = sw3566_candidates[index].addr;
    int64_t now = esp_timer_get_time();
    bool resumed = now - last_poll_us > SW3566_AVAILABILITY_US;
    last_poll_us = now;
    if (group.address != address || revision != snapshot->charge_revision ||
        apply != snapshot->charge_apply || resumed) {
        // 等到整组回读结束才发布新配置，离线恢复或应用期间不沿用旧读数。
        charge_diag_registers(&(charge_diag_regs_t){0});
        next = 0;
        resume_us = 0;
        group.address = address;
        revision = snapshot->charge_revision;
        apply = snapshot->charge_apply;
    }
    if (now < resume_us)
        return;

    static const struct {
        uint8_t reg;
        int16_t *result;
    } fields[] = {
        {SW3566_REG_MODE, &group.mode},
        {SW3566_REG_PD_MAX_W, &group.max_w},
        {SW3566_REG_TYPEC, &group.typec},
        {SW3566_REG_BIAS, &group.bias},
        {SW3566_REG_PD_PROFILES, &group.profiles},
        {SW3566_REG_PD_20V_CURRENT, &group.current20},
        {SW3566_REG_PD_CONFIG4, &group.precision},
        {SW3566_REG_PD_CURRENT_HIGH2, &group.high20},
        {SW3566_REG_PROTECTION, &group.protection},
        {SW3566_REG_HSMOS, &group.mos},
    };
    *fields[next].result = read_sw3566_optional_status(index, fields[next].reg);
    if (++next == sizeof(fields) / sizeof(fields[0])) {
        charge_diag_registers(&group);
        next = 0;
        resume_us = now + SW3566_READBACK_PAUSE_US;
    }
}

static void note_sw3566_diag_link(charge_diag_link_t link, uint8_t address)
{
    charge_diag_sample_t sample = {
        .link = link,
        .uptime_ms = (uint32_t)(esp_timer_get_time() / SW3566_DIAG_US_PER_MS),
        .address = address,
    };
    // 回到寄存器模式时立即刷新，避免暂时留下旧帧，误导两端的诊断界面。
    sw3566_diag_sample_us = 0;
    charge_log_offline();
    charge_diag_record(&sample);
}

static void note_sw3566_sample(size_t index, uint16_t vout_mv, uint16_t iout1_ma, uint16_t iout2_ma,
                               int16_t power_state, int16_t a1_status)
{
    static bool previous_low, previous_high;
    static int16_t previous_paths;
    static uint8_t previous_address;
    int64_t now = esp_timer_get_time();
    sw3566_diag_last_response_us = now;
    uint8_t address = sw3566_candidates[index].addr;
    bool low = vout_mv < CHARGE_DIAG_LOW_VOUT_MV;
    bool high = vout_mv >= CHARGE_LOG_HIGH_MV;
    const uint16_t path_mask =
        SW3566_BUCK_ON | SW3566_PORT1_PATH_ON | SW3566_PORT2_PATH_ON | SW3566_A_LOAD_PRESENT;
    int16_t paths = power_state < 0 ? power_state : (int16_t)(power_state & path_mask);
    bool changed = low != previous_low || paths != previous_paths || address != previous_address;
    // 高压起落沿立即检查保护标志，其余采样也保留前一帧电压和电流。
    if (sw3566_diag_sample_us != 0 && address == previous_address && high == previous_high) {
        // 闪断时加快取样，连续抖动也不能长期占用其他充电口的 I²C 总线。
        int64_t period = (changed || high) ? SW3566_DIAG_MIN_PERIOD_US : SW3566_DIAG_PERIOD_US;
        if (now - sw3566_diag_sample_us < period) {
            charge_diag_sample_t quick = {
                .uptime_ms = (uint32_t)(now / SW3566_DIAG_US_PER_MS),
                .address = address, .output_mv = vout_mv, .c1_ma = iout1_ma, .a1_ma = iout2_ma,
            };
            charge_log_bus(&quick, false);
            return;
        }
    }
    sw3566_diag_sample_us = now;
    previous_low = low;
    previous_high = high;
    previous_paths = paths;
    previous_address = address;
    int32_t die_c = sw3566_diagnostic_u16(index, SW3566_REG_DIE_HIGH);
    fan_sample_temperature(die_c);
    charge_diag_sample_t sample = {
        .link = CHARGE_DIAG_REGISTERS,
        .uptime_ms = (uint32_t)(now / SW3566_DIAG_US_PER_MS),
        .address = address,
        .output_mv = vout_mv,
        .c1_ma = iout1_ma,
        .a1_ma = iout2_ma,
        .input_mv = sw3566_diagnostic_u16(index, SW3566_REG_VIN_HIGH),
        .die_c = die_c > 0 && die_c <= 160 ? (int16_t)die_c : -1,
        .c1_status = sw3566_diagnostic_byte(index, SW3566_REG_PORT1_STATUS),
        .a1_status = a1_status,
        .power_status = power_state,
        .pd_status = sw3566_diagnostic_byte(index, SW3566_REG_PD_STATUS),
        .fault0 = sw3566_diagnostic_byte(index, SW3566_REG_FAULT0),
        .fault1 = sw3566_diagnostic_byte(index, SW3566_REG_FAULT1),
        .fault2 = sw3566_diagnostic_byte(index, SW3566_REG_FAULT2),
        .request_mv = sw3566_diagnostic_u16(index, SW3566_REG_PD_REQUEST_MV_HIGH),
        .request_ma = sw3566_diagnostic_u16(index, SW3566_REG_PD_REQUEST_MA_HIGH),
        .cable_status = read_sw3566_optional_status(index, SW3566_REG_CABLE_STATUS),
        .pd_cert_config = read_sw3566_optional_status(index, SW3566_REG_PD_CERT_CONFIG),
        .ufcs_config = read_sw3566_optional_status(index, SW3566_REG_UFCS_CONFIG),
    };
    charge_log_bus(&sample, true);
    charge_diag_record(&sample);
    ESP_LOGI("CHARGE", "SW3566 sample VIN=%d VOUT=%u mV I1=%u I2=%u mA STAT1=%d STAT2=%d "
                     "POWER=%d PD=%d FAULT0=%d FAULT1=%d FAULT2=%d PDREQ_MV=%d PDREQ_MA=%d",
             (int)sample.input_mv, vout_mv, iout1_ma, iout2_ma, sample.c1_status, sample.a1_status,
             power_state, sample.pd_status, sample.fault0, sample.fault1, sample.fault2,
             (int)sample.request_mv, (int)sample.request_ma);
}

static void apply_sw3566_v16_boot(size_t index)
{
    static bool applied;
    static const uint8_t seq[][2] = {
        {SW3566_REG_VDM, 0x00},
        {SW3566_REG_PD_CONFIG4, SW3566_PD_SPR_AVS_ENABLE},
        {SW3566_REG_SPR_AVS_LO_CURRENT, SW3566_SPR_AVS_5A},
        {SW3566_REG_SPR_AVS_HI_CURRENT, SW3566_SPR_AVS_5A},
        {SW3566_REG_ADC, SW3566_ADC_ENABLE_DIE},
    };
    if (applied)
        return;
    applied = true;
    ESP_LOGI("CHARGE", "SW3566 V16 boot writes");
    for (size_t step = 0; step < sizeof(seq) / sizeof(seq[0]); step++) {
        bool wrote = write_sw3566_register(index, seq[step][0], seq[step][1]);
        vTaskDelay(pdMS_TO_TICKS(SW3566_V16_SETTLE_MS));
        uint8_t readback = 0;
        bool got = read_sw3566_register(index, seq[step][0], &readback, false);
        ESP_LOGI("CHARGE", "SW3566 reg 0x%02x <- 0x%02x %s readback %s0x%02x", seq[step][0],
                 seq[step][1], wrote ? "ack" : "nack", got ? "" : "fail ", readback);
    }
}

static void set_sw3566_port_sample(station_port_t *port, uint8_t address, uint16_t voltage_mv,
                                   uint16_t current_ma, charge_path_t path)
{
    // 输出通路关闭时，共用母线电压和 ADC 零偏不属于该端口。
    port->address = address;
    if (path == CHARGE_PATH_UNKNOWN) {
        port->valid = false;
        set_proto(port, "未检测");
        return;
    }
    bool path_on = path == CHARGE_PATH_ON && voltage_mv != 0;
    port->voltage = path_on ? (float)voltage_mv / SW3566_MILLI_PER_UNIT : 0.0f;
    port->current = path_on ? (float)current_ma / SW3566_MILLI_PER_UNIT : 0.0f;
    port->power = port->voltage * port->current;
    port->valid = true;
    set_proto(port, port->current >= CHARGE_CURRENT_THRESHOLD_A ? "SW3566" : "待机");
}

static bool read_sw3566_host(size_t index, station_port_t *c1, station_port_t *a1,
                             const station_snapshot_t *snapshot)
{
    static bool reported[SW3566_CANDIDATE_COUNT];
    bool report = !reported[index];
    reported[index] = true;
    if (report) {
        uint8_t mode = 0;
        read_sw3566_register(index, SW3566_REG_MODE, &mode, true);
        (void)mode;
        apply_sw3566_v16_boot(index);
        note_sw3566_config(index);
    }

    uint16_t voltage_mv;
    uint16_t iout1_ma;
    uint16_t iout2_ma;
    if (!read_sw3566_u16(index, SW3566_REG_VOUT_HIGH, &voltage_mv, report) ||
        !read_sw3566_u16(index, SW3566_REG_IOUT1_HIGH, &iout1_ma, report) ||
        !read_sw3566_u16(index, SW3566_REG_IOUT2_HIGH, &iout2_ma, report))
        return false;
    if (voltage_mv > SW3566_MAX_VOUT_MV || iout1_ma > SW3566_MAX_PORT_CURRENT_MA ||
        iout2_ma > SW3566_MAX_PORT_CURRENT_MA)
        return false;

    int16_t power_state = sw3566_diagnostic_byte(index, SW3566_REG_POWER_STATUS);
    int16_t a1_status = read_sw3566_optional_status(index, SW3566_REG_PORT2_STATUS);
    note_sw3566_sample(index, voltage_mv, iout1_ma, iout2_ma, power_state, a1_status);
    service_sw3566_profile(index, iout1_ma, iout2_ma, snapshot);
    poll_sw3566_settings(index, snapshot);
    uint8_t address = sw3566_candidates[index].addr;
    set_sw3566_port_sample(c1, address, voltage_mv, iout1_ma,
                           charge_diag_path(true, power_state, a1_status));
    set_sw3566_port_sample(a1, address, voltage_mv, iout2_ma,
                           charge_diag_path(false, power_state, a1_status));
    return true;
}

static bool read_sw3566_bulk(size_t index, station_port_t *c1, station_port_t *a1)
{
    uint8_t packet[SW3566_BULK_FRAME_BYTES];
    if (!read_telem(sw3566_devs[index], packet))
        return false;
    float amps = (packet[0] & 0x3f) / 10.0f;
    float volts = (float)(((packet[4] & 0x03) << 8) | packet[3]) / 10.0f;
    if (!isfinite(volts) || !isfinite(amps) || volts > 36.0f || amps > 8.0f)
        return false;
    // 旧遥测帧只有一组读数，沿用 C1 汇总。
    c1->address = sw3566_candidates[index].addr;
    c1->voltage = volts;
    c1->current = amps;
    c1->power = volts * amps;
    c1->valid = true;
    set_proto(c1, (packet[0] & 0x80) ? "SW3566" : "待机");
    set_proto(a1, "共用C1");
    return true;
}

static void note_sw3566_miss(void)
{
    static bool noted;
    if (noted)
        return;
    noted = true;
    for (int channel = 0; channel < 4; channel++) {
        if (!select_channel(channel)) {
            ESP_LOGW("CHARGE", "mux ch%d select failed", channel);
            continue;
        }
        char found[96] = "";
        size_t used = 0;
        for (uint8_t addr = 0x08; addr < 0x78; addr++) {
            if (addr == MUX_ADDR || i2c_master_probe(bus, addr, 3) != ESP_OK)
                continue;
            int n = snprintf(found + used, sizeof(found) - used, " 0x%02X", addr);
            if (n < 0 || (size_t)n >= sizeof(found) - used)
                break;
            used += (size_t)n;
        }
        ESP_LOGW("CHARGE", "mux ch%d ack:%s", channel, found[0] ? found : " none");
    }
}
static bool read_sw3566(station_port_t *c1, station_port_t *a1, const station_snapshot_t *snapshot)
{
    if (!select_channel(SW3566_MUX_CHANNEL))
        return false;
    for (size_t offset = 0; offset < SW3566_CANDIDATE_COUNT; offset++) {
        size_t index = (sw3566_preferred + offset) % SW3566_CANDIDATE_COUNT;
        const sw3566_candidate_t *candidate = &sw3566_candidates[index];
        if (i2c_master_probe(bus, candidate->addr, SW3566_REGISTER_TIMEOUT_MS) != ESP_OK)
            continue;
        bool ok = candidate->register_frame ? read_sw3566_host(index, c1, a1, snapshot)
                                             : read_sw3566_bulk(index, c1, a1);
        if (!ok)
            continue;
        sw3566_preferred = index;
        if (!candidate->register_frame) {
            sw3566_diag_last_response_us = esp_timer_get_time();
            note_sw3566_diag_link(CHARGE_DIAG_TELEMETRY, candidate->addr);
        }
        return true;
    }
    return false;
}
static bool write_sw3526_byte(uint8_t reg, uint8_t value)
{
    const uint8_t cmd[] = {reg, value};
    return i2c_master_transmit(sw3526, cmd, sizeof(cmd), SW3526_WRITE_TIMEOUT_MS) == ESP_OK;
}

static bool write_sw3526_checked(uint8_t reg, uint8_t value)
{
    uint8_t actual;
    return write_sw3526_byte(reg, value) && read_byte(sw3526, reg, &actual) && actual == value;
}

static bool set_sw3526_power(uint8_t watts, uint8_t power, uint8_t source)
{
    // 低 6 位编码 12～63 W，64、65 W 回绕到 0、1。先写功率再选择寄存器。
    const uint8_t desired =
        (uint8_t)((power & ~SW3526_POWER_CODE_MASK) | (watts & SW3526_POWER_CODE_MASK));
    const uint8_t select = source | SW3526_SOURCE_REGISTER;
    static const uint8_t unlock[] = {0x20U, 0x40U, 0x80U};
    const size_t steps = sizeof(unlock) / sizeof(unlock[0]);
    for (size_t i = 0; i < steps; ++i) {
        if (!write_sw3526_byte(SW3526_REG_UNLOCK, unlock[i]))
            return false;
    }
    if (desired != power && !write_sw3526_checked(SW3526_REG_POWER_CFG, desired)) {
        if (!write_sw3526_checked(SW3526_REG_POWER_CFG, power))
            ESP_LOGW("CHARGE", "SW3526 restore power failed");
        return false;
    }
    if (select != source && !write_sw3526_checked(SW3526_REG_SOURCE, select)) {
        if (!write_sw3526_checked(SW3526_REG_SOURCE, source))
            ESP_LOGW("CHARGE", "SW3526 restore source failed");
        if (desired != power && !write_sw3526_checked(SW3526_REG_POWER_CFG, power))
            ESP_LOGW("CHARGE", "SW3526 restore power failed");
        return false;
    }
    return true;
}

static station_charge_apply_t apply_sw3526_power(uint8_t watts, const station_aux_status_t *status,
                                                 uint8_t *idle, uint8_t current, bool safe)
{
    if (status->apply == CHARGE_APPLY_DONE && status->read_w == watts)
        return CHARGE_APPLY_DONE;

    uint8_t power, source;
    if (!read_byte(sw3526, SW3526_REG_POWER_CFG, &power) ||
        !read_byte(sw3526, SW3526_REG_SOURCE, &source)) {
        *idle = 0;
        return CHARGE_APPLY_ERROR;
    }
    // 调压前 0x68 可能仍为上次的值。撤销修改时还要核对寄存器内待生效的功率。
    bool from_reg = (source & SW3526_SOURCE_REGISTER) != 0;
    bool configured =
        from_reg && (power & SW3526_POWER_CODE_MASK) == (watts & SW3526_POWER_CODE_MASK);
    if (status->read_w == watts && (!from_reg || configured)) {
        *idle = 0;
        return CHARGE_APPLY_DONE;
    }
    if (status->apply == CHARGE_APPLY_ERROR)
        return CHARGE_APPLY_ERROR;
    if (configured)
        return CHARGE_APPLY_WAIT_VOLTAGE;
    uint8_t state, cc;
    if (!safe || current != 0 || !read_byte(sw3526, SW3526_REG_STATE, &state) ||
        !read_byte(sw3526, SW3526_REG_CC, &cc) || (state & SW3526_PORT_OPEN) ||
        (cc & SW3526_CC_ATTACHED)) {
        *idle = 0;
        return CHARGE_APPLY_WAIT_UNPLUG;
    }
    if (++(*idle) < SW3526_IDLE_CHECKS)
        return CHARGE_APPLY_WAIT_UNPLUG;
    *idle = 0;
    // 不强制重启 Buck，等待新功率反映在 0x68 中。
    return set_sw3526_power(watts, power, source) ? CHARGE_APPLY_WAIT_VOLTAGE : CHARGE_APPLY_ERROR;
}

static void service_sw3526_power(size_t channel, const station_snapshot_t *snapshot,
                                 uint8_t version, uint8_t current, bool safe)
{
    static int64_t next_check_us[AUX_COUNT];
    static uint8_t idle[AUX_COUNT];
    int64_t now = esp_timer_get_time();
    if (now < next_check_us[channel])
        return;
    next_check_us[channel] = now + SW3526_POLL_US;
    station_aux_status_t status = snapshot->aux[channel];
    uint8_t raw = 0;
    uint8_t target = snapshot->charge_config.max_w[channel];
    bool read_ok = read_byte(sw3526, SW3526_REG_POWER_W, &raw);
    if (!read_ok || (version & SW3526_VERSION_MASK) != SW3526_VERSION ||
        (raw & SW3526_POWER_MASK) < CHARGE_AUX_MIN_W ||
        (raw & SW3526_POWER_MASK) > SW3526_POWER_MAX_W) {
        idle[channel] = 0;
        // 版本 1 的 0x68 和新版手册不吻合，只允许在 ESP32 保存预设。
        status = (station_aux_status_t){.preset_only = version == SW3526_LEGACY_ID};
    } else {
        if (!status.available || status.apply == CHARGE_APPLY_PENDING)
            idle[channel] = 0;
        status.available = true;
        status.read_w = raw & SW3526_POWER_MASK;
        status.apply = apply_sw3526_power(target, &status, &idle[channel], current, safe);
    }
    status.version = version;
    static uint8_t reported[AUX_COUNT];
    if (reported[channel] < SW3526_BOOT_SAMPLES || status.apply != snapshot->aux[channel].apply ||
        status.available != snapshot->aux[channel].available) {
        if (reported[channel] < SW3526_BOOT_SAMPLES)
            ++reported[channel];
        uint8_t port_state = 0, cc = 0, source = 0, power = 0;
        bool valid = read_byte(sw3526, SW3526_REG_STATE, &port_state) &&
                     read_byte(sw3526, SW3526_REG_CC, &cc) &&
                     read_byte(sw3526, SW3526_REG_POWER_CFG, &power) &&
                     read_byte(sw3526, SW3526_REG_SOURCE, &source);
        ESP_LOGI("CHARGE",
                 "SW3526 %s ver=%02x power=%d target=%u apply=%d state=%d cc=%d A7=%d AB=%d",
                 channel == AUX_C2 ? "C2" : "A2", version, read_ok ? raw : -1, target, status.apply,
                 valid ? port_state : -1, valid ? cc : -1, valid ? power : -1, valid ? source : -1);
    }
    station_aux_result(channel, snapshot->charge_revision, status);
}

static bool read_sw3526(size_t channel, station_port_t *port, const station_snapshot_t *snapshot)
{
    port->address = SW3526_ADDR;
    if (channel >= AUX_COUNT || !select_channel(SW3526_FIRST_CHANNEL + channel))
        return false;
    if (i2c_master_probe(bus, SW3526_ADDR, 20) != ESP_OK)
        return false;
    uint8_t version, high, low, current, proto, fault, limit_raw = 0;
    if (!read_byte(sw3526, SW_REG_VERSION, &version) || !read_byte(sw3526, SW_REG_VOUT_H, &high) ||
        !read_byte(sw3526, SW_REG_VOUT_L, &low) || !read_byte(sw3526, SW_REG_IOUT, &current))
        return false;
    proto = 0;
    fault = 0;
    bool proto_ok = read_byte(sw3526, SW_REG_PROTO, &proto);
    bool fault_ok = read_byte(sw3526, SW_REG_FAULT, &fault);
    if (read_byte(sw3526, SW_REG_ILIM, &limit_raw)) {
        port->limit_a = (1000 + (limit_raw & 0x3f) * 50) / 1000.0f;
        port->limit_valid = true;
    }
    float volts = ((((uint16_t)high << 4) | (low >> 4)) * 10) / 1000.0f;
    float amps = (((uint16_t)current << 4) * 2.5f) / 1000.0f;
    if (!isfinite(volts) || !isfinite(amps) || volts > 36.0f || amps > 5.0f)
        return false;
    port->voltage = volts;
    port->current = amps;
    port->power = volts * amps;
    port->valid = true;
    set_proto(port, sw3526_proto(proto, fault));
    if (fault_ok)
        charge_log_aux(channel, fault, (uint16_t)lroundf(volts * 1000.0f),
                       (uint16_t)lroundf(amps * 1000.0f));
    bool safe =
        proto_ok && fault_ok && !(proto & SW3526_FAST_ACTIVE) && !(fault & SW3526_FAULT_MASK);
    service_sw3526_power(channel, snapshot, version, current, safe);
    return true;
}
static void sampling(void *arg)
{
    (void)arg;
    charge_session_t sessions[4] = {0};
    sample_acc_t acc[4] = {0};
    bool calibrated[4] = {0};
    bool logged[3] = {0};
    int64_t window_us = 0;
    for (;;) {
        station_snapshot_t snapshot;
        station_snapshot(&snapshot);
        fan_update(&snapshot);
        uint32_t sample_delay_ms = POWER_SAMPLE_DELAY_MS;
        int64_t now = esp_timer_get_time();
        if (!use_chargers) {
            attach_chargers();
            if (!use_chargers)
                note_i2c_once();
        }
        if (use_chargers) {
            station_port_t ports[STATION_PORTS] = {0};
            if (!read_sw3566(&ports[0], &ports[1], &snapshot)) {
                if (now - sw3566_diag_last_response_us > SW3566_AVAILABILITY_US)
                    note_sw3566_diag_link(CHARGE_DIAG_UNAVAILABLE, 0);
                note_sw3566_miss();
                set_proto(&ports[0], "未检测");
                set_proto(&ports[1], "未检测");
            } else if (!logged[0]) {
                logged[0] = true;
                ESP_LOGI("CHARGE", "C1/A1 SW3566 0x%02x C1=%.2fW A1=%.2fW", ports[0].address,
                         ports[0].power, ports[1].power);
            }
            if (snapshot.charge_available && now - sw3566_last_seen_us > SW3566_AVAILABILITY_US)
                station_charge_available(false);
            if (!read_sw3526(AUX_C2, &ports[2], &snapshot)) {
                set_proto(&ports[2], "未检测");
                station_aux_result(AUX_C2, snapshot.charge_revision, (station_aux_status_t){0});
            } else if (!logged[1]) {
                logged[1] = true;
                ESP_LOGI("CHARGE", "C2 SW3526 %.2fV %.2fA limit %.2fA %s", ports[2].voltage,
                         ports[2].current, ports[2].limit_a, ports[2].proto);
            }
            if (!read_sw3526(AUX_A2, &ports[3], &snapshot)) {
                set_proto(&ports[3], "未检测");
                station_aux_result(AUX_A2, snapshot.charge_revision, (station_aux_status_t){0});
            } else if (!logged[2]) {
                logged[2] = true;
                ESP_LOGI("CHARGE", "A2 SW3526 %.2fV %.2fA limit %.2fA %s", ports[3].voltage,
                         ports[3].current, ports[3].limit_a, ports[3].proto);
            }
            if (ports[0].valid && ports[0].voltage >= CHARGE_LOG_HIGH_MV / 1000.0f)
                sample_delay_ms = POWER_HIGH_DELAY_MS;
            for (int i = 0; i < STATION_PORTS; i++) {
                // 先保存诊断原值，再清除断路前的显示均值。累计电量由会话单独维护。
                if (i < 2 && (!ports[i].valid || ports[i].voltage == 0.0f))
                    acc[i] = (sample_acc_t){0};
                take_sample(&acc[i], &ports[i], &sessions[i], now, snapshot.config.timeout);
            }
        } else {
            if (now - sw3566_diag_last_response_us > SW3566_AVAILABILITY_US)
                note_sw3566_diag_link(CHARGE_DIAG_UNAVAILABLE, 0);
            for (int i = 0; i < 4; i++) {
                station_port_t port = {.address = ina_addrs[i]};
                set_proto(&port, "INA226");
                if (!calibrated[i]) {
                    if (i2c_master_probe(bus, ina_addrs[i], 20) != ESP_OK)
                        goto sample_ina;
                    uint8_t id[2], die[2];
                    uint8_t reg = 0xfe;
                    if (i2c_master_transmit_receive(ina_devs[i], &reg, 1, id, 2, 100) != ESP_OK) {
                        goto sample_ina;
                    }
                    reg = 0xff;
                    if (i2c_master_transmit_receive(ina_devs[i], &reg, 1, die, 2, 100) != ESP_OK) {
                        goto sample_ina;
                    }
                    uint16_t manufacturer = ((uint16_t)id[0] << 8) | id[1];
                    uint16_t device = ((uint16_t)die[0] << 8) | die[1];
                    if (manufacturer != 0x5449 || (device & 0xfff0) != 0x2260)
                        goto sample_ina;
                    ina_lsb[i] = ina_max[i] / 32768.0f;
                    uint16_t cal = (uint16_t)(0.00512f / (ina_lsb[i] * 0.005f));
                    uint8_t config[] = {5, cal >> 8, cal};
                    uint8_t mode[] = {0, 0x45, 0x27};
                    if (i2c_master_transmit(ina_devs[i], config, 3, 100) != ESP_OK ||
                        i2c_master_transmit(ina_devs[i], mode, 3, 100) != ESP_OK)
                        goto sample_ina;
                    calibrated[i] = true;
                    ESP_LOGI("INA226", "channel %d address 0x%02x", i, ina_addrs[i]);
                }
                uint8_t raw_v[2], raw_i[2], raw_p[2];
                uint8_t reg_v = 2, reg_i = 4, reg_p = 3;
                if (i2c_master_transmit_receive(ina_devs[i], &reg_v, 1, raw_v, 2, 100) == ESP_OK &&
                    i2c_master_transmit_receive(ina_devs[i], &reg_i, 1, raw_i, 2, 100) == ESP_OK &&
                    i2c_master_transmit_receive(ina_devs[i], &reg_p, 1, raw_p, 2, 100) == ESP_OK) {
                    port.voltage = (((uint16_t)raw_v[0] << 8) | raw_v[1]) * 0.00125f;
                    port.current = (int16_t)(((uint16_t)raw_i[0] << 8) | raw_i[1]) * ina_lsb[i];
                    port.power = (((uint16_t)raw_p[0] << 8) | raw_p[1]) * 25.0f * ina_lsb[i];
                    port.valid = isfinite(port.voltage) && isfinite(port.current) &&
                                 isfinite(port.power) && port.voltage <= 40 &&
                                 fabsf(port.current) <= ina_max[i] * 1.1f;
                } else
                    calibrated[i] = false;
            sample_ina:
                take_sample(&acc[i], &port, &sessions[i], now, snapshot.config.timeout);
            }
        }
        if (window_us == 0)
            window_us = now;
        if (now - window_us >= 1000000) {
            for (int i = 0; i < 4; i++)
                flush_average(i, &acc[i], &sessions[i]);
            window_us = now;
        }
        vTaskDelay(pdMS_TO_TICKS(sample_delay_ms));
    }
}
static esp_err_t add_dev(uint8_t addr, uint32_t scl_wait_us, i2c_master_dev_handle_t *out)
{
    i2c_device_config_t dev = {.dev_addr_length = I2C_ADDR_BIT_LEN_7,
                               .device_address = addr,
                               .scl_speed_hz = 100000,
                               .scl_wait_us = scl_wait_us};
    return i2c_master_bus_add_device(bus, &dev, out);
}
static bool attach_chargers(void)
{
    if (use_chargers)
        return true;
    if (!bus || i2c_master_probe(bus, MUX_ADDR, 80) != ESP_OK)
        return false;
    if (!mux && add_dev(MUX_ADDR, 0, &mux) != ESP_OK)
        return false;
    if (!sw3526 && add_dev(SW3526_ADDR, 0, &sw3526) != ESP_OK)
        return false;
    for (size_t index = 0; index < SW3566_CANDIDATE_COUNT; index++) {
        const sw3566_candidate_t *candidate = &sw3566_candidates[index];
        if (sw3566_devs[index])
            continue;
        if (candidate->addr == SW3526_ADDR) {
            sw3566_devs[index] = sw3526;
            continue;
        }
        uint32_t scl_wait_us = candidate->register_frame ? SW3566_REGISTER_SCL_WAIT_US : 0;
        if (add_dev(candidate->addr, scl_wait_us, &sw3566_devs[index]) != ESP_OK)
            return false;
    }
    use_chargers = true;
    ESP_LOGI("CHARGE", "TCA9544A 0x70, SW3526 0x3C, SW3566 scan, IO8 fan control");
    return true;
}
static void note_i2c_once(void)
{
    static bool noted;
    if (noted || !bus)
        return;
    noted = true;
    char found[120] = "";
    size_t used = 0;
    for (uint8_t addr = 0x08; addr < 0x78; addr++) {
        if (i2c_master_probe(bus, addr, 8) != ESP_OK)
            continue;
        int n = snprintf(found + used, sizeof(found) - used, " 0x%02X", addr);
        if (n < 0 || (size_t)n >= sizeof(found) - used)
            break;
        used += (size_t)n;
    }
    ESP_LOGW("CHARGE", "bus scan:%s sda=%d scl=%d", found[0] ? found : " none",
             gpio_get_level(I2C_SDA), gpio_get_level(I2C_SCL));
}
esp_err_t station_start_power(void)
{
    esp_err_t fan_err = fan_init();
    if (fan_err != ESP_OK)
        return fan_err;
    i2c_master_bus_config_t cfg = {.i2c_port = I2C_NUM_0,
                                   .sda_io_num = I2C_SDA,
                                   .scl_io_num = I2C_SCL,
                                   .clk_source = I2C_CLK_SRC_DEFAULT,
                                   .glitch_ignore_cnt = 7,
                                   .flags.enable_internal_pullup = true};
    esp_err_t err = i2c_new_master_bus(&cfg, &bus);
    if (err != ESP_OK)
        return err;
    for (int i = 0; i < 10 && !attach_chargers(); i++)
        vTaskDelay(pdMS_TO_TICKS(50));
    if (!use_chargers) {
        for (int i = 0; i < 4; i++) {
            err = add_dev(ina_addrs[i], 0, &ina_devs[i]);
            if (err != ESP_OK)
                return err;
        }
        ESP_LOGW("CHARGE", "no TCA9544A, using INA226");
    }
    return xTaskCreate(sampling, "power", 6144, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
