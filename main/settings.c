#include "station.h"
#include "accessories.h"
#include "charge_log.h"
#include "device_storage.h"
#include "hs_weather.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "mbedtls/base64.h"
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>

static SemaphoreHandle_t state_lock;
static SemaphoreHandle_t command_lock;
static station_snapshot_t state;
static const char charge_config_key[] = "swChargeCfg";
const char *const station_pd_keys[PD_CURRENT_COUNT] = {"pd5vMa",  "pd9vMa", "pd12vMa", "pd15vMa",
                                                       "pd20vMa", "pps0Ma", "pps1Ma",  "pps2Ma"};
const char *const station_aux_keys[AUX_COUNT] = {"c2MaxW", "a2MaxW"};
static const station_charge_config_t charge_default = {
    .protocols = CHARGE_PROTOCOL_MASK,
    .legacy_protocols = CHARGE_LEGACY_MASK,
    .pd_profiles = CHARGE_PD_PROFILE_DEFAULT,
    .pd_version = CHARGE_PD_VERSION_DEFAULT,
    .pd_ma = {3000U, 3000U, 3000U, 3000U, 5000U, 3000U, 3000U, 5000U},
    .dual_ma = {3000U, 3000U},
    .max_w = {CHARGE_AUX_MAX_W, CHARGE_AUX_MAX_W},
};
static const char *keys[] = {"brightness", "nightBright", "nightModeIsOn", "skinKind", "maxPower",
                             "startTime",  "stopTime",    "timeThreshold", "page",      "tips"};
void station_init_state(void)
{
    state_lock = xSemaphoreCreateMutex();
    command_lock = xSemaphoreCreateMutex();
    if (!state_lock || !command_lock)
        abort();
    state.config = (station_config_t){.brightness = 35,
                                      .night_brightness = 8,
                                      .max_power = 300,
                                      .night_start = 2200,
                                      .night_stop = 700,
                                      .timeout = 3,
                                      .page = PAGE_AUTO,
                                      .tips = 1};
    state.charge_config = charge_default;
    strcpy(state.status, "Starting");
}
void station_snapshot(station_snapshot_t *out)
{
    xSemaphoreTake(state_lock, portMAX_DELAY);
    *out = state;
    xSemaphoreGive(state_lock);
}
void station_update_port(int i, const station_port_t *p)
{
    if (i < 0 || i >= 4)
        return;
    xSemaphoreTake(state_lock, portMAX_DELAY);
    state.ports[i] = *p;
    xSemaphoreGive(state_lock);
}
void station_charge_result(uint32_t revision, station_charge_apply_t result)
{
    xSemaphoreTake(state_lock, portMAX_DELAY);
    if (state.charge_revision == revision)
        state.charge_apply = result;
    xSemaphoreGive(state_lock);
}

void station_charge_available(bool available)
{
    xSemaphoreTake(state_lock, portMAX_DELAY);
    if (available && !state.charge_available)
        state.charge_apply = CHARGE_APPLY_PENDING;
    state.charge_available = available;
    xSemaphoreGive(state_lock);
}

void station_aux_result(size_t channel, uint32_t revision, station_aux_status_t result)
{
    if (channel >= AUX_COUNT)
        return;
    xSemaphoreTake(state_lock, portMAX_DELAY);
    if (state.charge_revision == revision)
        state.aux[channel] = result;
    xSemaphoreGive(state_lock);
}

void station_network_state(bool connected, const char *ip)
{
    xSemaphoreTake(state_lock, portMAX_DELAY);
    state.wifi_connected = connected;
    if (connected)
        state.wifi_reason = 0;
    snprintf(state.ip, sizeof(state.ip), "%s", ip ? ip : "");
    xSemaphoreGive(state_lock);
}
void station_wifi_diag(const char *ssid, int reason)
{
    xSemaphoreTake(state_lock, portMAX_DELAY);
    if (ssid)
        snprintf(state.wifi_ssid, sizeof(state.wifi_ssid), "%s", ssid);
    state.wifi_reason = reason;
    xSemaphoreGive(state_lock);
}
const char *station_wifi_fail(int reason)
{
    switch (reason) {
    case 0:
        return "";
    case 15:
    case 204:
        return "Wi-Fi 握手超时，请检查信号和加密设置";
    case 202:
        return "密码错误或路由器拒绝了连接";
    case 201:
        return "找不到这个 Wi-Fi，请确认是 2.4 GHz 且名称正确";
    case 203:
        return "已找到热点，但关联失败";
    case 200:
        return "信号中断，路由器无响应";
    case 2:
    case 23:
        return "认证失败，请核对密码和加密方式";
    case 8:
        return "路由器主动断开了连接";
    default:
        return "联网失败";
    }
}
void station_status(const char *text)
{
    xSemaphoreTake(state_lock, portMAX_DELAY);
    snprintf(state.status, sizeof(state.status), "%s", text);
    xSemaphoreGive(state_lock);
}
void station_ota_state(bool busy, uint8_t progress, const char *text)
{
    xSemaphoreTake(state_lock, portMAX_DELAY);
    state.ota_busy = busy;
    state.ota_progress = progress;
    snprintf(state.status, sizeof(state.status), "%s", text);
    xSemaphoreGive(state_lock);
}

bool station_night_window(unsigned now, unsigned start, unsigned stop)
{
    unsigned n = (now / 100) * 60 + now % 100, a = (start / 100) * 60 + start % 100,
             b = (stop / 100) * 60 + stop % 100;
    return a < b ? n >= a && n < b : n >= a || n < b;
}
static bool hhmm(int n)
{
    return n >= 0 && n <= 2359 && n % 100 < 60;
}
int station_dual_code(uint16_t ma)
{
    static const uint16_t values_ma[] = {1500U, 2000U, 2400U, 3000U};
    const size_t count = sizeof(values_ma) / sizeof(values_ma[0]);
    for (size_t i = 0; i < count; ++i) {
        if (ma == values_ma[i])
            return (int)i;
    }
    return -1;
}

static bool valid_charge_config(const station_charge_config_t *c)
{
    for (size_t i = 0; i < PD_CURRENT_COUNT; ++i) {
        uint16_t max_ma = i < PD_20V ? CHARGE_PD_STANDARD_MA : CHARGE_PD_MAX_MA;
        if (c->pd_ma[i] < CHARGE_PD_MIN_MA || c->pd_ma[i] > max_ma ||
            c->pd_ma[i] % CHARGE_PD_STEP_MA != 0)
            return false;
    }
    for (size_t i = 0; i < AUX_COUNT; ++i) {
        if (c->max_w[i] < CHARGE_AUX_MIN_W || c->max_w[i] > CHARGE_AUX_MAX_W)
            return false;
    }
    return station_dual_code(c->dual_ma[DUAL_C1]) >= 0 &&
           station_dual_code(c->dual_ma[DUAL_A1]) >= 0 &&
           !(c->legacy_protocols & ~CHARGE_LEGACY_MASK) &&
           !(c->pd_profiles & ~CHARGE_PD_PROFILE_MASK) &&
           (c->pd_version == CHARGE_PD_VERSION_ORIGINAL ||
            c->pd_version == CHARGE_PD_VERSION_DEFAULT);
}

esp_err_t station_load_settings(void)
{
    nvs_handle_t h;
    esp_err_t e = storage_open("devConfig", NVS_READONLY, &h);
    if (e == ESP_ERR_NVS_NOT_FOUND)
        return ESP_OK;
    if (e != ESP_OK)
        return e;
    station_config_t c = state.config;
    nvs_get_u8(h, keys[0], &c.brightness);
    nvs_get_u8(h, keys[1], &c.night_brightness);
    nvs_get_u8(h, keys[2], &c.night_enabled);
    nvs_get_u8(h, keys[3], &c.skin);
    nvs_get_u16(h, keys[4], &c.max_power);
    nvs_get_u16(h, keys[5], &c.night_start);
    nvs_get_u16(h, keys[6], &c.night_stop);
    nvs_get_u16(h, keys[7], &c.timeout);
    nvs_get_u8(h, keys[8], &c.page);
    nvs_get_u8(h, keys[9], &c.tips);
    enum { LEGACY_CHARGE_BYTES = 6U };
    _Static_assert(offsetof(station_charge_config_t, pd_ma[PD_9V]) == LEGACY_CHARGE_BYTES,
                   "legacy charge configuration layout");
    station_charge_config_t charge = charge_default;
    size_t charge_size = sizeof(charge);
    if (nvs_get_blob(h, charge_config_key, &charge, &charge_size) == ESP_OK &&
        (charge_size == LEGACY_CHARGE_BYTES || charge_size == sizeof(charge)) &&
        valid_charge_config(&charge))
        state.charge_config = charge;
    nvs_close(h);
    if (c.brightness > 100)
        c.brightness = 35;
    if (c.night_brightness > 100)
        c.night_brightness = 8;
    if (c.night_enabled > 1)
        c.night_enabled = 0;
    if (c.skin > 3)
        c.skin = 0;
    if (c.max_power < 1 || c.max_power > 1000)
        c.max_power = 300;
    if (!hhmm(c.night_start))
        c.night_start = 2200;
    if (!hhmm(c.night_stop))
        c.night_stop = 700;
    if (c.timeout > 3600)
        c.timeout = 60;
    if (c.page >= PAGE_LOG)
        c.page = 0;
    if (c.tips > 1)
        c.tips = 1;
    state.config = c;
    return ESP_OK;
}
static esp_err_t save_config(const station_config_t *c)
{
    nvs_handle_t h;
    esp_err_t e = storage_open("devConfig", NVS_READWRITE, &h);
    if (e != ESP_OK)
        return e;
    const uint8_t small[] = {c->brightness, c->night_brightness, c->night_enabled, c->skin};
    for (int i = 0; i < 4 && e == ESP_OK; i++)
        e = nvs_set_u8(h, keys[i], small[i]);
    const uint16_t large[] = {c->max_power, c->night_start, c->night_stop, c->timeout};
    for (int i = 0; i < 4 && e == ESP_OK; i++)
        e = nvs_set_u16(h, keys[i + 4], large[i]);
    if (e == ESP_OK)
        e = nvs_set_u8(h, keys[8], c->page);
    if (e == ESP_OK)
        e = nvs_set_u8(h, keys[9], c->tips);
    if (e == ESP_OK)
        e = nvs_commit(h);
    nvs_close(h);
    return e;
}
static bool get_int(const cJSON *o, const char *key, int min, int max, int *out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsBool(v)) {
        *out = cJSON_IsTrue(v);
        return *out >= min && *out <= max;
    }
    if (!cJSON_IsNumber(v) || !isfinite(v->valuedouble) || v->valuedouble < min ||
        v->valuedouble > max || v->valuedouble != (int)v->valuedouble)
        return false;
    *out = (int)v->valuedouble;
    return true;
}
static bool get_charge_int(const cJSON *o, const char *key, int min, int max, int *out)
{
    return cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(o, key)) && get_int(o, key, min, max, out);
}

static bool parse_charge_config(const cJSON *o, station_charge_config_t *config)
{
    int protocols, legacy, profiles, version, value;
    if (!cJSON_IsObject(o) ||
        !get_charge_int(o, "protocols", 0, CHARGE_PROTOCOL_MASK, &protocols) ||
        !get_charge_int(o, "legacy", 0, CHARGE_LEGACY_MASK, &legacy) ||
        !get_charge_int(o, "pdProfiles", 0, CHARGE_PD_PROFILE_MASK, &profiles) ||
        !get_charge_int(o, "pdVersion", CHARGE_PD_VERSION_ORIGINAL, CHARGE_PD_VERSION_DEFAULT,
                        &version))
        return false;
    config->protocols = (uint8_t)protocols;
    config->legacy_protocols = (uint8_t)legacy;
    config->pd_profiles = (uint8_t)profiles;
    config->pd_version = (uint8_t)version;

    // 旧维护工具只发 5 V，缺少的新字段沿用设备已保存的值。
    for (size_t i = 0; i < PD_CURRENT_COUNT; ++i) {
        const char *key = station_pd_keys[i];
        if (i != PD_5V && !cJSON_GetObjectItemCaseSensitive(o, key))
            continue;
        if (!get_charge_int(o, key, CHARGE_PD_MIN_MA, CHARGE_PD_MAX_MA, &value))
            return false;
        config->pd_ma[i] = (uint16_t)value;
    }
    const char *dual_keys[DUAL_COUNT] = {"dualC1Ma", "dualA1Ma"};
    for (size_t i = 0; i < DUAL_COUNT; ++i) {
        if (!cJSON_GetObjectItemCaseSensitive(o, dual_keys[i]))
            continue;
        if (!get_charge_int(o, dual_keys[i], 0, CHARGE_PD_STANDARD_MA, &value))
            return false;
        config->dual_ma[i] = (uint16_t)value;
    }
    for (size_t i = 0; i < AUX_COUNT; ++i) {
        const char *key = station_aux_keys[i];
        if (!cJSON_GetObjectItemCaseSensitive(o, key))
            continue;
        if (!get_charge_int(o, key, CHARGE_AUX_MIN_W, CHARGE_AUX_MAX_W, &value))
            return false;
        config->max_w[i] = (uint8_t)value;
    }
    return valid_charge_config(config);
}

static esp_err_t set_charge_config(const cJSON *o, const station_snapshot_t *current)
{
    station_charge_config_t config = current->charge_config;
    if (!parse_charge_config(o, &config))
        return ESP_ERR_INVALID_ARG;

    const size_t shared_size = offsetof(station_charge_config_t, max_w);
    bool shared_changed = memcmp(&config, &current->charge_config, shared_size) != 0;
    if (shared_changed && !current->charge_available)
        return ESP_ERR_NOT_SUPPORTED;
    bool changed = shared_changed;
    for (size_t i = 0; i < AUX_COUNT; ++i) {
        if (config.max_w[i] != current->charge_config.max_w[i]) {
            if (!current->aux[i].available && !current->aux[i].preset_only)
                return ESP_ERR_NOT_SUPPORTED;
            changed = true;
        }
    }
    if (changed) {
        nvs_handle_t handle;
        esp_err_t err = storage_open("devConfig", NVS_READWRITE, &handle);
        if (err != ESP_OK)
            return err;
        err = nvs_set_blob(handle, charge_config_key, &config, sizeof(config));
        if (err == ESP_OK)
            err = nvs_commit(handle);
        nvs_close(handle);
        if (err != ESP_OK)
            return err;
    }
    xSemaphoreTake(state_lock, portMAX_DELAY);
    // 某一路改值时，不触发其他路重新协商。原值重试只处理失败项。
    if (shared_changed || (!changed && state.charge_apply == CHARGE_APPLY_ERROR))
        state.charge_apply = CHARGE_APPLY_PENDING;
    for (size_t i = 0; i < AUX_COUNT; ++i) {
        if (config.max_w[i] != state.charge_config.max_w[i] ||
            (!changed && state.aux[i].apply == CHARGE_APPLY_ERROR))
            state.aux[i].apply = CHARGE_APPLY_PENDING;
    }
    state.charge_config = config;
    ++state.charge_revision;
    xSemaphoreGive(state_lock);
    return ESP_OK;
}

static esp_err_t apply_json(const char *text, size_t length)
{
    if (!text || length < 2 || length > 4096 || memchr(text, 0, length))
        return ESP_ERR_INVALID_ARG;
    unsigned depth = 0;
    bool quoted = false, escaped = false;
    for (size_t i = 0; i < length; i++) {
        unsigned char c = text[i];
        if (quoted) {
            if (escaped)
                escaped = false;
            else if (c == '\\')
                escaped = true;
            else if (c == '"')
                quoted = false;
        } else if (c == '"')
            quoted = true;
        else if (c == '{' || c == '[') {
            if (++depth > 24)
                return ESP_ERR_INVALID_ARG;
        } else if (c == '}' || c == ']') {
            if (!depth)
                return ESP_ERR_INVALID_ARG;
            --depth;
        }
    }
    if (depth || quoted)
        return ESP_ERR_INVALID_ARG;
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(text, length, &end, false);
    if (end)
        while (end < text + length && isspace((unsigned char)*end))
            end++;
    if (!cJSON_IsObject(root) || end != text + length) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = ESP_OK;
    bool changed = false, handled = false;
    station_snapshot_t s;
    station_snapshot(&s);
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(root, "saveChargeLog");
    if (o) {
        err = cJSON_IsTrue(o) ? charge_log_save() : ESP_ERR_INVALID_ARG;
        goto done;
    }
    o = cJSON_GetObjectItemCaseSensitive(root, "setChargeAdvanced");
    if (o) {
        err = set_charge_config(o, &s);
        goto done;
    }
    if (cJSON_GetObjectItemCaseSensitive(root, "setFan") ||
        cJSON_GetObjectItemCaseSensitive(root, "fanTest")) {
        err = fan_command(root);
        goto done;
    }
    station_config_t c = s.config;
    int v;
#define INT_COMMAND(name, member, low, high)                                                       \
    do {                                                                                           \
        o = cJSON_GetObjectItemCaseSensitive(root, name);                                          \
        if (o) {                                                                                   \
            handled = true;                                                                        \
            if (!get_int(o, "value", low, high, &v)) {                                             \
                err = ESP_ERR_INVALID_ARG;                                                         \
                goto done;                                                                         \
            }                                                                                      \
            c.member = v;                                                                          \
            changed = true;                                                                        \
        }                                                                                          \
    } while (0)
    INT_COMMAND("setBright", brightness, 0, 100);
    INT_COMMAND("setMaxPower", max_power, 1, 1000);
    INT_COMMAND("setSkinKind", skin, 0, 3);
    INT_COMMAND("setTimeOut", timeout, 0, 3600);
    INT_COMMAND("setPage", page, 0, PAGE_WEATHER);
    INT_COMMAND("setTips", tips, 0, 1);
    o = cJSON_GetObjectItemCaseSensitive(root, "setNight");
    if (o) {
        handled = true;
        int enabled, bright, start, stop;
        if (!get_int(o, "nightModeIsOn", 0, 1, &enabled) ||
            !get_int(o, "nightBright", 0, 100, &bright) ||
            !get_int(o, "startTime", 0, 2359, &start) || !get_int(o, "stopTime", 0, 2359, &stop) ||
            !hhmm(start) || !hhmm(stop)) {
            err = ESP_ERR_INVALID_ARG;
            goto done;
        }
        c.night_enabled = enabled;
        c.night_brightness = bright;
        c.night_start = start;
        c.night_stop = stop;
        changed = true;
    }
    if (changed) {
        xSemaphoreTake(state_lock, portMAX_DELAY);
        err = save_config(&c);
        if (err == ESP_OK)
            state.config = c;
        xSemaphoreGive(state_lock);
        if (err != ESP_OK)
            goto done;
        if (!c.tips) {
            station_present_clear();
            xSemaphoreTake(state_lock, portMAX_DELAY);
            state.alert_mode = 0;
            xSemaphoreGive(state_lock);
        }
    }
    o = cJSON_GetObjectItemCaseSensitive(root, "setWiFi");
    if (o) {
        handled = true;
        const cJSON *ssid = cJSON_GetObjectItemCaseSensitive(o, "ssid"),
                    *pw = cJSON_GetObjectItemCaseSensitive(o, "psw");
        if (!pw)
            pw = cJSON_GetObjectItemCaseSensitive(o, "password");
        if (!cJSON_IsString(ssid) || !cJSON_IsString(pw)) {
            err = ESP_ERR_INVALID_ARG;
            goto done;
        }
        err = station_save_wifi(ssid->valuestring, pw->valuestring);
        if (err != ESP_OK)
            goto done;
    }
    o = cJSON_GetObjectItemCaseSensitive(root, "scanWiFi");
    if (o) {
        handled = true;
        err = station_scan_wifi();
        if (err != ESP_OK)
            goto done;
    }
    o = cJSON_GetObjectItemCaseSensitive(root, "scanBle");
    if (o) {
        handled = true;
        err = station_scan_ble();
        if (err != ESP_OK)
            goto done;
    }
    o = cJSON_GetObjectItemCaseSensitive(root, "setLocation");
    if (o) {
        handled = true;
        const cJSON *mode = cJSON_GetObjectItemCaseSensitive(o, "mode");
        hs_weather_snapshot_t weather;
        if (!cJSON_IsString(mode) || hs_weather_get(&weather) != ESP_OK) {
            err = ESP_ERR_INVALID_ARG;
            goto done;
        }
        hs_weather_config_t cfg = weather.config;
        cfg.enabled = 1;
        cfg.reserved[0] = 0;
        cfg.reserved[1] = 0;
        if (!strcmp(mode->valuestring, "auto")) {
            cfg.version = 2;
            cfg.auto_location = 1;
        } else if (!strcmp(mode->valuestring, "custom")) {
            const cJSON *city = cJSON_GetObjectItemCaseSensitive(o, "city");
            const cJSON *lat = cJSON_GetObjectItemCaseSensitive(o, "latitude");
            const cJSON *lon = cJSON_GetObjectItemCaseSensitive(o, "longitude");
            const cJSON *zone = cJSON_GetObjectItemCaseSensitive(o, "timezone");
            if (!cJSON_IsString(city) || !city->valuestring[0] ||
                strlen(city->valuestring) >= sizeof(cfg.city)) {
                err = ESP_ERR_INVALID_ARG;
                goto done;
            }
            cfg.version = 1;
            cfg.auto_location = 0;
            memset(cfg.city, 0, sizeof(cfg.city));
            memcpy(cfg.city, city->valuestring, strlen(city->valuestring) + 1);
            if (cJSON_IsNumber(lat) || cJSON_IsNumber(lon) || cJSON_IsString(zone)) {
                if (!cJSON_IsNumber(lat) || !cJSON_IsNumber(lon) || !cJSON_IsString(zone) ||
                    !isfinite(lat->valuedouble) || !isfinite(lon->valuedouble) ||
                    !hs_weather_timezone_valid(zone->valuestring)) {
                    err = ESP_ERR_INVALID_ARG;
                    goto done;
                }
                cfg.latitude_e6 = (int32_t)llround(lat->valuedouble * 1000000.0);
                cfg.longitude_e6 = (int32_t)llround(lon->valuedouble * 1000000.0);
                memset(cfg.timezone, 0, sizeof(cfg.timezone));
                memcpy(cfg.timezone, zone->valuestring, strlen(zone->valuestring) + 1);
            } else {
                cfg.latitude_e6 = 0;
                cfg.longitude_e6 = 0;
                memset(cfg.timezone, 0, sizeof(cfg.timezone));
                cfg.reserved[0] = 1;
            }
        } else {
            err = ESP_ERR_INVALID_ARG;
            goto done;
        }
        err = hs_weather_configure(&cfg);
        if (err != ESP_OK)
            goto done;
    }
    o = cJSON_GetObjectItemCaseSensitive(root, "setImage");
    if (o) {
        handled = true;
        err = station_image_packet(o);
        if (err != ESP_OK)
            goto done;
    }
    o = cJSON_GetObjectItemCaseSensitive(root, "setOTA");
    if (o) {
        handled = true;
        int begin;
        if (!get_int(o, "isBeginOTA", 0, 1, &begin)) {
            err = ESP_ERR_INVALID_ARG;
            goto done;
        }
        if (begin) {
            const cJSON *url = cJSON_GetObjectItemCaseSensitive(o, "url");
            if (!cJSON_IsString(url)) {
                err = ESP_ERR_INVALID_ARG;
                goto done;
            }
            err = station_start_ota(url->valuestring);
        }
    }
    o = cJSON_GetObjectItemCaseSensitive(root, "refreshWeather");
    if (o) {
        handled = true;
        hs_weather_refresh();
    }
    o = cJSON_GetObjectItemCaseSensitive(root, "setActive");
    if (o) {
        handled = true; /* New firmware has no vendor activation requirement. */
    }
    o = cJSON_GetObjectItemCaseSensitive(root, "present");
    if (o) {
        handled = true;
        const cJSON *clear = cJSON_GetObjectItemCaseSensitive(o, "clear");
        if (cJSON_IsTrue(clear)) {
            station_present_clear();
        } else {
            int offset = 0;
            const cJSON *data = cJSON_GetObjectItemCaseSensitive(o, "data");
            const cJSON *flush = cJSON_GetObjectItemCaseSensitive(o, "flush");
            if (!cJSON_IsString(data) || !get_int(o, "offset", 0, LCD_WIDTH * LCD_HEIGHT * 2, &offset)) {
                err = ESP_ERR_INVALID_ARG;
                goto done;
            }
            unsigned char raw[768];
            size_t n = 0;
            int rc = mbedtls_base64_decode(raw, sizeof(raw), &n, (const unsigned char *)data->valuestring,
                                           strlen(data->valuestring));
            if (rc != 0 || (n & 1)) {
                err = ESP_ERR_INVALID_SIZE;
                goto done;
            }
            err = station_present_write((size_t)offset, raw, n, cJSON_IsTrue(flush));
        }
    }
    o = cJSON_GetObjectItemCaseSensitive(root, "setAlert");
    if (o) {
        handled = true;
        const cJSON *mode = cJSON_GetObjectItemCaseSensitive(o, "mode");
        const cJSON *source = cJSON_GetObjectItemCaseSensitive(o, "source");
        uint8_t alert = 0;
        if (!cJSON_IsString(mode)) {
            err = ESP_ERR_INVALID_ARG;
            goto done;
        }
        if (!strcmp(mode->valuestring, "confirm"))
            alert = 1;
        else if (!strcmp(mode->valuestring, "done"))
            alert = 2;
        else if (strcmp(mode->valuestring, "off")) {
            err = ESP_ERR_INVALID_ARG;
            goto done;
        }
        char src[12] = "CURSOR";
        if (cJSON_IsString(source) && source->valuestring[0])
            snprintf(src, sizeof(src), "%.11s", source->valuestring);
        for (char *p = src; *p; ++p)
            *p = (char)toupper((unsigned char)*p);
        xSemaphoreTake(state_lock, portMAX_DELAY);
        if (!state.config.tips)
            alert = 0;
        state.alert_mode = alert;
        snprintf(state.alert_source, sizeof(state.alert_source), "%s", src);
        xSemaphoreGive(state_lock);
    }
    o = cJSON_GetObjectItemCaseSensitive(root, "stopApp");
    if (o)
        station_set_held(true);
    o = cJSON_GetObjectItemCaseSensitive(root, "runApp");
    if (o)
        station_set_held(false);
    if (!handled)
        err = ESP_ERR_NOT_SUPPORTED;
done:
    cJSON_Delete(root);
    return err;
}
esp_err_t station_apply_json(const char *text, size_t length)
{
    xSemaphoreTake(command_lock, portMAX_DELAY);
    esp_err_t e = apply_json(text, length);
    xSemaphoreGive(command_lock);
    return e;
}
bool station_write_fields(status_stream_t *out, const station_snapshot_t *s, bool extended)
{
    const char *names[] = {"C1", "A1", "C2", "A2"};
    for (size_t i = 0; i < STATION_PORTS; ++i) {
        const station_port_t *p = &s->ports[i];
        if (!status_object(out, names[i]) || !status_fixed(out, "V", p->voltage, 2U) ||
            !status_fixed(out, "I", p->current, 3U) || !status_fixed(out, "P", p->power, 2U))
            return false;
        bool limit =
            p->limit_valid ? status_fixed(out, "L", p->limit_a, 2U) : status_number(out, "L", -1);
        if (!limit || !status_number(out, "T", p->seconds) || !status_text(out, "S", p->proto))
            return false;
        if (extended &&
            (!status_bool(out, "valid", p->valid) || !status_number(out, "mAh", p->charge_mah) ||
             !status_number(out, "Wh", p->energy_wh)))
            return false;
        if (!status_end(out))
            return false;
    }
    const station_config_t *cfg = &s->config;
    return status_object(out, "config") && status_text(out, "Ver", STATION_VERSION) &&
           status_number(out, "wifiState", s->wifi_connected ? 2 : 0) &&
           status_number(out, "bright", cfg->brightness) &&
           status_number(out, "maxPower", cfg->max_power) &&
           status_number(out, "nightModeIsOn", cfg->night_enabled) &&
           status_number(out, "nightBright", cfg->night_brightness) &&
           status_number(out, "startTime", cfg->night_start) &&
           status_number(out, "stopTime", cfg->night_stop) &&
           status_number(out, "imgState", cfg->skin) &&
           status_number(out, "timeOut", cfg->timeout) && status_number(out, "isActivated", 1) &&
           status_number(out, "page", cfg->page) && status_number(out, "tips", cfg->tips) &&
           status_end(out);
}

size_t station_json(char *out, size_t size)
{
    station_snapshot_t s;
    station_snapshot(&s);
    status_stream_t stream = {.data = out, .capacity = size};
    if (!status_begin(&stream) || !station_write_fields(&stream, &s, false) || !status_end(&stream))
        return 0;
    return stream.used;
}
