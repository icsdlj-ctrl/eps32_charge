#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include "esp_err.h"
#include "status_stream.h"

#define STATION_VERSION "1.1.7-charge.50"
#define LCD_WIDTH 428
#define LCD_HEIGHT 142
// 保留 JPEG 4:2:0 的一行 MCU，剩余内存留给 TLS 和实时状态读取。
#define LCD_BAND 16
#define LCD_GAP_X 0
#define LCD_GAP_Y 12
#define LCD_MOSI 1
#define LCD_SCLK 0
#define LCD_CS 6
#define LCD_DC 10
#define LCD_RST 3
#define LCD_BACKLIGHT 7
#define I2C_SDA 4
#define I2C_SCL 5
#define RELAY_GPIO 8
#define STATION_PORTS 4

enum {
    CHARGE_FLOW_TOP = 60,
    CHARGE_FLOW_ROWS = 24,
    CHARGE_FLOW_FRAME_MS = 80U,
};

typedef enum {
    PAGE_AUTO = 0,
    PAGE_CHARGE = 1,
    PAGE_CLOCK = 2,
    PAGE_WEATHER = 3,
    PAGE_LOG = 4,
    PAGE_BOOT = 5
} station_page_t;
enum {
    CHARGE_PROTOCOL_MASK = 0xffU,
    CHARGE_LEGACY_MASK = 0xfeU,
    CHARGE_PD_PROFILE_MASK = 0xfeU,
    CHARGE_PD_PROFILE_DEFAULT = CHARGE_PD_PROFILE_MASK,
    CHARGE_PD_VERSION_DEFAULT = 8U,
    CHARGE_PD_VERSION_ORIGINAL = 6U,
    CHARGE_PD_MIN_MA = 500U,
    CHARGE_PD_STANDARD_MA = 3000U,
    CHARGE_PD_MAX_MA = 5000U,
    CHARGE_PD_STEP_MA = 50U,
    CHARGE_AUX_MIN_W = 12U,
    CHARGE_AUX_MAX_W = 65U,
};
enum { PD_5V, PD_9V, PD_12V, PD_15V, PD_20V, PD_PPS0, PD_PPS1, PD_PPS2, PD_CURRENT_COUNT };
enum { AUX_C2, AUX_A2, AUX_COUNT };
enum { DUAL_C1, DUAL_A1, DUAL_COUNT };

extern const char *const station_pd_keys[PD_CURRENT_COUNT];
extern const char *const station_aux_keys[AUX_COUNT];
int station_dual_code(uint16_t ma);

typedef struct {
    uint8_t protocols;
    uint8_t legacy_protocols;
    uint8_t pd_profiles;
    uint8_t pd_version;
    // 保持旧版前 6 字节布局，原 5 V 电流对应 pd_ma[PD_5V]。
    uint16_t pd_ma[PD_CURRENT_COUNT];
    uint16_t dual_ma[DUAL_COUNT];
    uint8_t max_w[AUX_COUNT];
} station_charge_config_t;

typedef enum {
    CHARGE_APPLY_PENDING = 0,
    CHARGE_APPLY_WAIT_UNPLUG,
    CHARGE_APPLY_DONE,
    CHARGE_APPLY_ERROR,
    CHARGE_APPLY_WAIT_VOLTAGE,
} station_charge_apply_t;

typedef struct {
    station_charge_apply_t apply;
    uint8_t read_w;
    uint8_t version;
    bool preset_only;
    bool available;
} station_aux_status_t;

typedef struct {
    uint8_t brightness, night_brightness, night_enabled, skin;
    uint16_t max_power, night_start, night_stop, timeout;
    uint8_t page;
    uint8_t tips;
} station_config_t;
typedef struct {
    float voltage, current, power, limit_a;
    double charge_mah, energy_wh;
    uint32_t seconds;
    bool valid, connected, limit_valid;
    uint8_t address;
    char proto[16];
} station_port_t;

static inline bool station_port_loaded(const station_port_t *port)
{
    // 高压小电流也要沿用原充电页的唤醒条件。
    return port->valid && (port->connected || port->power >= 0.5f);
}

typedef struct {
    station_config_t config;
    station_charge_config_t charge_config;
    station_charge_apply_t charge_apply;
    uint32_t charge_revision;
    bool charge_available;
    station_aux_status_t aux[AUX_COUNT];
    station_port_t ports[STATION_PORTS];
    bool wifi_connected;
    char ip[16];
    char wifi_ssid[33];
    int wifi_reason;
    uint8_t ota_progress;
    bool ota_busy;
    char status[64];
    uint8_t alert_mode;
    char alert_source[12];
    const struct charge_log_view *log_view;
} station_snapshot_t;
typedef struct {
    char name[32];
    char addr[18];
    int8_t rssi;
} station_ble_device_t;

void station_init_state(void);
void station_snapshot(station_snapshot_t *out);
void station_update_port(int index, const station_port_t *port);
void station_charge_result(uint32_t revision, station_charge_apply_t result);
void station_charge_available(bool available);
void station_aux_result(size_t channel, uint32_t revision, station_aux_status_t result);
void station_network_state(bool connected, const char *ip);
void station_wifi_diag(const char *ssid, int reason);
const char *station_wifi_fail(int reason);
void station_status(const char *text);
void station_ota_state(bool busy, uint8_t progress, const char *text);
esp_err_t station_load_settings(void);
esp_err_t station_apply_json(const char *text, size_t length);
size_t station_json(char *out, size_t size);
bool station_write_fields(status_stream_t *out, const station_snapshot_t *s, bool extended);
bool station_night_window(unsigned now, unsigned start, unsigned stop);
esp_err_t station_start_power(void);
void station_display_hold_dark(void);
esp_err_t station_start_display(void);
bool station_copy_frame(uint8_t *buffer, size_t offset, size_t size);
bool station_stream_frame(bool (*write)(const uint8_t *data, size_t size, void *ctx), void *ctx);
esp_err_t station_start_usb(void);
bool station_catch_boot_stop(void);
bool station_app_held(void);
void station_set_held(bool held);
bool station_weather_tile(uint16_t *, int, int, unsigned, const station_snapshot_t *,
                          int *, int *, int *);
void station_render(uint16_t *buffer, const station_snapshot_t *s, int page, const struct tm *local,
                    bool valid, unsigned anim, int origin_y, int rows);
esp_err_t station_present_write(size_t offset, const uint8_t *data, size_t length, bool flush);
esp_err_t station_present_flush(void);
void station_present_clear(void);
bool station_present_active(void);
bool station_rotate_portrait(uint16_t *buffer);
esp_err_t station_start_network(void);
esp_err_t station_save_wifi(const char *ssid, const char *password);
esp_err_t station_scan_wifi(void);
int station_signal_percent(int rssi);
esp_err_t station_start_ble(void);
esp_err_t station_scan_ble(void);
int station_ble_copy(station_ble_device_t *out, int max);
esp_err_t station_start_ota(const char *url);
esp_err_t station_images_init(void);
esp_err_t station_image_packet(const void *json_object);
bool station_image_read(int kind, uint8_t **data, size_t *length);
