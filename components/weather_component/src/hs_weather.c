#include "hs_weather.h"
#include "hs_location.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "device_storage.h"
#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define POLL_MS 5000
#define REFRESH_SECONDS 1800
#define STALE_SECONDS 3600
#define MIN_REQUEST_SECONDS 60
static SemaphoreHandle_t lock;
static TaskHandle_t worker;
static hs_weather_snapshot_t state;
static uint32_t generation;
static int64_t updated_us;

typedef struct {
    char *body;
    size_t used;
    size_t capacity;
    bool overflow;
    size_t limit;
} response_t;

static bool text_ok(const char *s, size_t size)
{
    if (!memchr(s, 0, size))
        return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p)
        if (*p < 0x20 || *p == 0x7f)
            return false;
    return true;
}
static bool config_valid(const hs_weather_config_t *c)
{
    if (!c || (c->version != 1 && c->version != 2) || c->enabled > 1 || c->auto_location > 1 ||
        c->reserved[0] > 1 || c->reserved[1] || !text_ok(c->city, sizeof(c->city)) ||
        !text_ok(c->timezone, sizeof(c->timezone)))
        return false;
    if (!c->enabled)
        return true;
    if (c->timezone[0] && !hs_weather_timezone_valid(c->timezone))
        return false;
    if (c->auto_location)
        return true;
    if (!c->city[0])
        return false;
    if (c->reserved[0])
        return true;
    return hs_weather_coordinates_valid(c->latitude_e6, c->longitude_e6) &&
           hs_weather_timezone_valid(c->timezone);
}
static bool load_weather_keys(nvs_handle_t handle, hs_weather_config_t *cfg)
{
    uint32_t schema = 0;
    if (nvs_get_u32(handle, "schema", &schema) != ESP_OK || schema < 1)
        return false;
    hs_weather_config_t loaded = {0};
    uint32_t version = 0;
    if (nvs_get_u32(handle, "ver", &version) != ESP_OK)
        return false;
    loaded.version = version;
    nvs_get_i32(handle, "lat", &loaded.latitude_e6);
    nvs_get_i32(handle, "lon", &loaded.longitude_e6);
    size_t n = sizeof(loaded.city);
    nvs_get_str(handle, "city", loaded.city, &n);
    n = sizeof(loaded.timezone);
    nvs_get_str(handle, "tz", loaded.timezone, &n);
    nvs_get_u8(handle, "en", &loaded.enabled);
    nvs_get_u8(handle, "auto", &loaded.auto_location);
    nvs_get_u8(handle, "pend", &loaded.reserved[0]);
    if (!config_valid(&loaded))
        return false;
    *cfg = loaded;
    return true;
}
static bool load_weather_blob(nvs_handle_t handle, hs_weather_config_t *cfg)
{
    size_t size = 0;
    if (nvs_get_blob(handle, "location", NULL, &size) != ESP_OK ||
        size < offsetof(hs_weather_config_t, enabled) + 1 || size > 512)
        return false;
    uint8_t raw[512];
    if (nvs_get_blob(handle, "location", raw, &size) != ESP_OK)
        return false;
    hs_weather_config_t loaded = {0};
    memcpy(&loaded, raw, size < sizeof(loaded) ? size : sizeof(loaded));
    loaded.city[sizeof(loaded.city) - 1] = 0;
    loaded.timezone[sizeof(loaded.timezone) - 1] = 0;
    if (!config_valid(&loaded))
        return false;
    *cfg = loaded;
    return true;
}
static esp_err_t save_weather_config(const hs_weather_config_t *cfg)
{
    nvs_handle_t handle;
    esp_err_t err = storage_open("hs_weather", NVS_READWRITE, &handle);
    if (err != ESP_OK)
        return err;
    uint32_t schema = 1;
    if (nvs_get_u32(handle, "schema", &schema) != ESP_OK || schema < 1)
        schema = 1;
    err = nvs_set_u32(handle, "schema", schema);
    if (err == ESP_OK)
        err = nvs_set_u32(handle, "ver", cfg->version);
    if (err == ESP_OK)
        err = nvs_set_i32(handle, "lat", cfg->latitude_e6);
    if (err == ESP_OK)
        err = nvs_set_i32(handle, "lon", cfg->longitude_e6);
    if (err == ESP_OK)
        err = nvs_set_str(handle, "city", cfg->city);
    if (err == ESP_OK)
        err = nvs_set_str(handle, "tz", cfg->timezone);
    if (err == ESP_OK)
        err = nvs_set_u8(handle, "en", cfg->enabled);
    if (err == ESP_OK)
        err = nvs_set_u8(handle, "auto", cfg->auto_location);
    if (err == ESP_OK)
        err = nvs_set_u8(handle, "pend", cfg->reserved[0]);
    if (err == ESP_OK)
        err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

static esp_err_t on_http(esp_http_client_event_t *event)
{
    response_t *r = event->user_data;
    if (event->event_id == HTTP_EVENT_ON_DATA && event->data_len > 0) {
        size_t n = (size_t)event->data_len;
        if (n > r->limit - r->used) {
            r->overflow = true;
            return ESP_ERR_NO_MEM;
        }
        size_t needed = r->used + n + 1;
        if (needed > r->capacity) {
            size_t capacity = r->capacity * 2;
            if (capacity < needed)
                capacity = needed;
            if (capacity > r->limit + 1)
                capacity = r->limit + 1;
            char *body = realloc(r->body, capacity);
            if (!body) {
                r->overflow = true;
                return ESP_ERR_NO_MEM;
            }
            r->body = body;
            r->capacity = capacity;
        }
        memcpy(r->body + r->used, event->data, n);
        r->used += n;
        r->body[r->used] = 0;
    }
    return ESP_OK;
}

static void coordinate(char *out, size_t size, int32_t value)
{
    uint32_t absolute = value < 0 ? (uint32_t)(-(int64_t)value) : (uint32_t)value;
    snprintf(out, size, "%s%" PRIu32 ".%06" PRIu32, value < 0 ? "-" : "", absolute / 1000000,
             absolute % 1000000);
}

static esp_err_t fetch_body(const char *url, size_t limit, const char *referer, char **out, size_t *size)
{
    response_t response = {.body = malloc(1024), .capacity = 1024, .limit = limit};
    if (!response.body)
        return ESP_ERR_NO_MEM;
    response.body[0] = 0;
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 12000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .event_handler = on_http,
        .user_data = &response,
        .disable_auto_redirect = true,
        .buffer_size = 1024,
        .user_agent = "HoloStation-Weather/0.1",
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    esp_err_t err = ESP_ERR_NO_MEM;
    if (client) {
        if (referer)
            esp_http_client_set_header(client, "Referer", referer);
        err = esp_http_client_perform(client);
        int status = esp_http_client_get_status_code(client);
        if (response.overflow)
            err = ESP_ERR_INVALID_SIZE;
        if (err == ESP_OK && status != 200)
            err = ESP_FAIL;

        esp_http_client_cleanup(client);
    }
    if (err == ESP_OK) {
        *out = response.body;
        *size = response.used;
    } else
        free(response.body);
    return err;
}

static bool url_encode(char *out, size_t size, const char *in);
static const struct {
    const char *key;
    const char *code;
} sojson_places[] = {
    {"guangzhou", "101280101"}, {"shaoguan", "101280201"}, {"shenzhen", "101280601"},
    {"zhuhai", "101280701"},    {"shantou", "101280501"},  {"foshan", "101280800"},
    {"jiangmen", "101281101"},  {"zhanjiang", "101281001"}, {"maoming", "101282001"},
    {"zhaoqing", "101280901"},  {"huizhou", "101280301"},  {"meizhou", "101280401"},
    {"shanwei", "101282101"},   {"heyuan", "101281201"},   {"yangjiang", "101281801"},
    {"qingyuan", "101281301"},  {"dongguan", "101281601"}, {"zhongshan", "101281701"},
    {"chaozhou", "101281501"},  {"jieyang", "101281901"},  {"yunfu", "101281401"},
    {"beijing", "101010100"},   {"shanghai", "101020100"}, {"tianjin", "101030100"},
    {"chongqing", "101040100"}, {"hangzhou", "101210101"}, {"nanjing", "101190101"},
    {"wuhan", "101200101"},     {"chengdu", "101270101"},  {"xian", "101110101"},
    {"xi'an", "101110101"},     {"广州", "101280101"},     {"珠海", "101280701"},
    {"深圳", "101280601"},
};
static const char *sojson_code(const char *name)
{
    char key[48];
    size_t n = 0;
    if (!name)
        return NULL;
    for (const unsigned char *p = (const unsigned char *)name; *p && n + 1 < sizeof(key); p++)
        key[n++] = (char)tolower(*p);
    key[n] = 0;
    for (size_t i = 0; i < sizeof(sojson_places) / sizeof(sojson_places[0]); i++)
        if (!strcmp(key, sojson_places[i].key))
            return sojson_places[i].code;
    return NULL;
}
static esp_err_t fetch_sojson(const char *code, hs_weather_forecast_t *out)
{
    char url[128];
    int len = snprintf(url, sizeof(url), "http://t.weather.sojson.com/api/weather/city/%s", code);
    if (len < 0 || (size_t)len >= sizeof(url))
        return ESP_ERR_INVALID_SIZE;
    char *body = NULL;
    size_t size = 0;
    int64_t started = esp_timer_get_time();
    esp_err_t err = fetch_body(url, HS_WEATHER_JSON_LIMIT, NULL, &body, &size);
    if (err == ESP_OK && !hs_weather_parse_sojson(body, size, out))
        err = ESP_ERR_INVALID_RESPONSE;
    free(body);
    ESP_LOGI("WEATHER", "sojson %s %lld ms", esp_err_to_name(err),
             (long long)((esp_timer_get_time() - started) / 1000));
    return err;
}
static esp_err_t fetch_cn(const char *code, hs_weather_forecast_t *out)
{
    char forecast_url[96], observe_url[96];
    int forecast_len = snprintf(forecast_url, sizeof(forecast_url),
                                "http://d1.weather.com.cn/weixinfc/%s.html", code);
    int observe_len = snprintf(observe_url, sizeof(observe_url),
                               "http://d1.weather.com.cn/sk_2d/%s.html", code);
    if (forecast_len < 0 || observe_len < 0 || (size_t)forecast_len >= sizeof(forecast_url) ||
        (size_t)observe_len >= sizeof(observe_url))
        return ESP_ERR_INVALID_SIZE;
    char *forecast = NULL, *observe = NULL;
    size_t forecast_size = 0, observe_size = 0;
    int64_t started = esp_timer_get_time();
    esp_err_t err = fetch_body(forecast_url, HS_WEATHER_JSON_LIMIT, "http://www.weather.com.cn/",
                               &forecast, &forecast_size);
    if (err == ESP_OK)
        err = fetch_body(observe_url, 4096, "http://www.weather.com.cn/", &observe, &observe_size);
    if (err == ESP_OK && !hs_weather_parse_cn(forecast, forecast_size, observe, observe_size, out))
        err = ESP_ERR_INVALID_RESPONSE;
    free(forecast);
    free(observe);
    ESP_LOGI("WEATHER", "weather.com.cn %s %lld ms", esp_err_to_name(err),
             (long long)((esp_timer_get_time() - started) / 1000));
    return err;
}
static esp_err_t fetch(const hs_weather_config_t *c, hs_weather_forecast_t *out)
{
    const char *code = sojson_code(c->city);
    if (code && (fetch_sojson(code, out) == ESP_OK || fetch_cn(code, out) == ESP_OK))
        return ESP_OK;
    char latitude[20], longitude[20], zone[192], url[768];
    coordinate(latitude, sizeof(latitude), c->latitude_e6);
    coordinate(longitude, sizeof(longitude), c->longitude_e6);
    size_t z = 0;
    for (const char *p = c->timezone; *p; ++p) {
        if (*p == '+') {
            memcpy(zone + z, "%2B", 3);
            z += 3;
        } else
            zone[z++] = *p;
    }
    zone[z] = 0;
    int len = snprintf(
        url, sizeof(url),
        "https://api.open-meteo.com/v1/forecast?latitude=%s&longitude=%s"
        "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m"
        "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
        "&temperature_unit=celsius&wind_speed_unit=kmh&timezone=%s&forecast_days=3",
        latitude, longitude, zone);
    if (len < 0 || (size_t)len >= sizeof(url))
        return ESP_ERR_INVALID_SIZE;
    char *body = NULL;
    size_t size = 0;
    int64_t started = esp_timer_get_time();
    esp_err_t err = fetch_body(url, HS_WEATHER_JSON_LIMIT, NULL, &body, &size);
    if (err == ESP_OK && !hs_weather_parse(body, size, out))
        err = ESP_ERR_INVALID_RESPONSE;
    free(body);
    ESP_LOGI("WEATHER", "open-meteo %s %lld ms", esp_err_to_name(err),
             (long long)((esp_timer_get_time() - started) / 1000));
    return err;
}
static esp_err_t locate(hs_weather_config_t *cfg, uint32_t revision)
{
    char *body = NULL;
    size_t size = 0;
    hs_location_t result;
    int64_t started = esp_timer_get_time();
    esp_err_t err = fetch_body(
        "http://ip-api.com/json/?fields=status,city,lat,lon,timezone", 4096, NULL, &body, &size);
    if (err == ESP_OK && !hs_ip_parse(body, size, &result))
        err = ESP_ERR_INVALID_RESPONSE;
    ESP_LOGI("WEATHER", "ip-api %s %lld ms", esp_err_to_name(err),
             (long long)((esp_timer_get_time() - started) / 1000));
    free(body);
    if (err != ESP_OK)
        return err;
    hs_weather_config_t updated = *cfg;
    updated.latitude_e6 = result.latitude_e6;
    updated.longitude_e6 = result.longitude_e6;
    memset(updated.city, 0, sizeof(updated.city));
    memset(updated.timezone, 0, sizeof(updated.timezone));
    strcpy(updated.city, result.city);
    strcpy(updated.timezone, result.timezone);
    updated.reserved[0] = 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (generation != revision) {
        xSemaphoreGive(lock);
        return ESP_ERR_INVALID_STATE;
    }
    bool changed = memcmp(&state.config, &updated, sizeof(updated)) != 0;
    if (changed)
        err = save_weather_config(&updated);
    /* This session can still use the verified location if cache persistence fails. */
    if (changed) {
        state.config = updated;
        state.quake = (hs_quake_t){0};
        state.quake_checked = 0;
        state.quake_online = false;
        state.has_data = false;
        updated_us = 0;
    }
    state.location_cached = false;
    xSemaphoreGive(lock);
    *cfg = updated;
    return ESP_OK;
}
static bool url_encode(char *out, size_t size, const char *in)
{
    size_t z = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p; ++p) {
        bool plain = isalnum(*p) || *p == '-' || *p == '_' || *p == '.';
        size_t need = plain ? 1 : 3;
        if (z + need >= size)
            return false;
        if (plain)
            out[z++] = (char)*p;
        else {
            snprintf(out + z, 4, "%%%02X", *p);
            z += 3;
        }
    }
    out[z] = 0;
    return true;
}
static esp_err_t geocode(hs_weather_config_t *cfg, uint32_t revision)
{
    char encoded[160], url[384];
    if (!url_encode(encoded, sizeof(encoded), cfg->city))
        return ESP_ERR_INVALID_SIZE;
    int len = snprintf(url, sizeof(url),
                       "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=1&language=zh"
                       "&format=json",
                       encoded);
    if (len < 0 || (size_t)len >= sizeof(url))
        return ESP_ERR_INVALID_SIZE;
    char *body = NULL;
    size_t size = 0;
    hs_location_t result;
    esp_err_t err = fetch_body(url, HS_WEATHER_JSON_LIMIT, NULL, &body, &size);
    if (err == ESP_OK && !hs_geocode_parse(body, size, &result))
        err = ESP_ERR_INVALID_RESPONSE;
    free(body);
    if (err != ESP_OK)
        return err;
    hs_weather_config_t updated = *cfg;
    updated.latitude_e6 = result.latitude_e6;
    updated.longitude_e6 = result.longitude_e6;
    memset(updated.city, 0, sizeof(updated.city));
    memset(updated.timezone, 0, sizeof(updated.timezone));
    strcpy(updated.city, result.city);
    strcpy(updated.timezone, result.timezone);
    updated.auto_location = 0;
    updated.reserved[0] = 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (generation != revision) {
        xSemaphoreGive(lock);
        return ESP_ERR_INVALID_STATE;
    }
    err = save_weather_config(&updated);
    state.config = updated;
    state.has_data = false;
    updated_us = 0;
    xSemaphoreGive(lock);
    *cfg = updated;
    return ESP_OK;
}

static void set_status(hs_weather_status_t status, uint32_t revision)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    if (generation == revision)
        state.status = status;
    xSemaphoreGive(lock);
}

static esp_err_t feed_chunk(esp_http_client_event_t *event)
{
    if (event->event_id == HTTP_EVENT_ON_DATA && event->data_len > 0)
        hs_feed_bytes(event->user_data, event->data, event->data_len);
    return ESP_OK;
}

static void check_quakes(hs_weather_config_t cfg, uint32_t revision)
{
    static hs_feed_t feed;
    memset(&feed, 0, sizeof(feed));
    feed.now = time(NULL);
    feed.lat = cfg.latitude_e6 / 1000000.;
    feed.lon = cfg.longitude_e6 / 1000000.;
    esp_http_client_config_t options = {
        .url = "https://earthquake.usgs.gov/earthquakes/feed/v1.0/summary/4.5_day.csv",
        .timeout_ms = 10000, .buffer_size = 1024, .disable_auto_redirect = true,
        .crt_bundle_attach = esp_crt_bundle_attach, .user_agent = "PowerHub/1.1",
        .event_handler = feed_chunk, .user_data = &feed,
    };
    esp_http_client_handle_t client = esp_http_client_init(&options);
    bool ok = client && esp_http_client_perform(client) == ESP_OK &&
              esp_http_client_get_status_code(client) == 200 &&
              esp_http_client_is_complete_data_received(client);
    if (client)
        esp_http_client_cleanup(client);
    hs_feed_bytes(&feed, "\n", 1);
    ok = ok && feed.header && !feed.failed;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (generation == revision) {
        state.quake_online = ok;
        if (ok) {
            state.quake_checked = time(NULL);
            state.quake = feed.best;
        }
    }
    xSemaphoreGive(lock);
    ESP_LOGI("USGS", "feed=%d event=%lld", ok, (long long)feed.best.epoch);
}

static void weather_task(void *arg)
{
    (void)arg;
    uint32_t revision = UINT32_MAX;
    unsigned failures = 0;
    int64_t due_us = 0, last_request_us = -60000000;
    int64_t quake_due = 0;
    bool previously_online = false;
    for (;;) {
        uint32_t notification = 0;
        xTaskNotifyWait(0, UINT32_MAX, &notification, pdMS_TO_TICKS(POLL_MS));
        hs_weather_config_t cfg;
        uint32_t current_revision;
        xSemaphoreTake(lock, portMAX_DELAY);
        cfg = state.config;
        current_revision = generation;
        xSemaphoreGive(lock);
        if (revision != current_revision) {
            revision = current_revision;
            quake_due = 0;
            due_us = 0;
            failures = 0;
            previously_online = false;
        }
        if (notification)
            due_us = 0;
        if (!cfg.enabled) {
            set_status(HS_WEATHER_UNCONFIGURED, revision);
            continue;
        }
        wifi_ap_record_t access_point;
        bool online = esp_wifi_sta_get_ap_info(&access_point) == ESP_OK;
        if (!online) {
            set_status(HS_WEATHER_WAIT_NETWORK, revision);
            previously_online = false;
            continue;
        }
        if (!previously_online)
            due_us = 0;
        previously_online = true;
        /* The existing clock task must perform SNTP synchronization first. */
        if (time(NULL) < 1704067200) {
            set_status(HS_WEATHER_WAIT_CLOCK, revision);
            continue;
        }
        int64_t now_us = esp_timer_get_time();
        if (now_us < due_us || now_us - last_request_us < MIN_REQUEST_SECONDS * 1000000LL) {
            if (now_us >= quake_due && !cfg.reserved[0] && cfg.city[0]) {
                check_quakes(cfg, revision);
                quake_due = esp_timer_get_time() + 600000000LL;
            }
            continue;
        }
        last_request_us = now_us;
        esp_err_t geo_error = ESP_OK;
        if (cfg.auto_location || cfg.reserved[0]) {
            set_status(HS_WEATHER_LOCATING, revision);
            geo_error = cfg.auto_location ? locate(&cfg, revision) : geocode(&cfg, revision);
            xSemaphoreTake(lock, portMAX_DELAY);
            if (generation == revision)
                state.location_cached = geo_error != ESP_OK && cfg.city[0] && !cfg.reserved[0];
            xSemaphoreGive(lock);
        }
        bool located = !cfg.reserved[0] &&
                       hs_weather_coordinates_valid(cfg.latitude_e6, cfg.longitude_e6) &&
                       hs_weather_timezone_valid(cfg.timezone);
        hs_weather_forecast_t forecast;
        esp_err_t err = geo_error;
        if (located) {
            set_status(HS_WEATHER_FETCHING, revision);
            err = fetch(&cfg, &forecast);
        }
        xSemaphoreTake(lock, portMAX_DELAY);
        if (generation == revision) {
            state.last_error = err;
            if (err == ESP_OK) {
                state.temperature_jump = state.has_data && updated_us &&
                    esp_timer_get_time() - updated_us <= 3600000000LL ?
                    forecast.temperature_c - state.forecast.temperature_c : 0;
                state.forecast = forecast;
                state.has_data = true;
                state.status = HS_WEATHER_READY;
                state.fetched_at_epoch = time(NULL);
                updated_us = esp_timer_get_time();
            } else
                state.status = HS_WEATHER_ERROR;
        }
        xSemaphoreGive(lock);
        if (err == ESP_OK) {
            failures = 0;
            due_us = esp_timer_get_time() + REFRESH_SECONDS * 1000000LL;
        } else {
            if (failures < 4)
                ++failures;
            unsigned delay = 60u << (failures - 1);
            due_us = esp_timer_get_time() + (int64_t)delay * 1000000;
        }
    }
}

esp_err_t hs_weather_start(void)
{
    if (worker)
        return ESP_OK;
    if (lock)
        return ESP_ERR_INVALID_STATE;
    lock = xSemaphoreCreateMutex();
    if (!lock)
        return ESP_ERR_NO_MEM;
    memset(&state, 0, sizeof(state));
    state.config.version = 1;
    state.status = HS_WEATHER_UNCONFIGURED;
    nvs_handle_t handle;
    esp_err_t err = storage_open("hs_weather", NVS_READONLY, &handle);
    if (err == ESP_OK) {
        if (!load_weather_keys(handle, &state.config))
            load_weather_blob(handle, &state.config);
        nvs_close(handle);
    } else if (err != ESP_ERR_NVS_NOT_FOUND)
        goto failed;
    if (xTaskCreate(weather_task, "hs_weather", 8192, NULL, 2, &worker) != pdPASS) {
        err = ESP_ERR_NO_MEM;
        goto failed;
    }
    return ESP_OK;
failed:
    vSemaphoreDelete(lock);
    lock = NULL;
    return err;
}

esp_err_t hs_weather_configure(const hs_weather_config_t *config)
{
    if (!config_valid(config))
        return ESP_ERR_INVALID_ARG;
    if (!worker || !lock)
        return ESP_ERR_INVALID_STATE;
    hs_weather_config_t normalized = {0};
    normalized.version = config->version;
    normalized.latitude_e6 = config->latitude_e6;
    normalized.longitude_e6 = config->longitude_e6;
    normalized.enabled = config->enabled;
    normalized.auto_location = config->auto_location;
    normalized.reserved[0] = config->reserved[0];
    memcpy(normalized.city, config->city, strlen(config->city) + 1);
    memcpy(normalized.timezone, config->timezone, strlen(config->timezone) + 1);
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t err = save_weather_config(&normalized);
    if (err == ESP_OK) {
        memset(&state, 0, sizeof(state));
        state.config = normalized;
        state.status = normalized.enabled ? HS_WEATHER_WAIT_NETWORK : HS_WEATHER_UNCONFIGURED;
        updated_us = 0;
        ++generation;
    }
    xSemaphoreGive(lock);
    if (err == ESP_OK)
        xTaskNotify(worker, 1, eSetBits);
    return err;
}

esp_err_t hs_weather_get(hs_weather_snapshot_t *out)
{
    if (!out)
        return ESP_ERR_INVALID_ARG;
    if (!lock)
        return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(lock, portMAX_DELAY);
    *out = state;
    int64_t now = time(NULL);
    if (out->quake.epoch > now || now - out->quake.epoch > 86400)
        out->quake.epoch = 0;
    if (now - out->quake_checked > 1200 || out->status == HS_WEATHER_WAIT_NETWORK)
        out->quake_online = false;
    if (out->has_data) {
        out->age_seconds = (uint32_t)((esp_timer_get_time() - updated_us) / 1000000);
        out->stale = out->age_seconds >= STALE_SECONDS || out->last_error != ESP_OK ||
                     out->location_cached || out->status == HS_WEATHER_WAIT_NETWORK ||
                     out->status == HS_WEATHER_WAIT_CLOCK;
    }
    xSemaphoreGive(lock);
    return ESP_OK;
}

const char *hs_weather_notice(const hs_weather_snapshot_t *w)
{
    if (!w->has_data || w->stale)
        return "";
    if (w->forecast.wind_kmh >= 60)
        return "大风";
    if (fabs(w->temperature_jump) >= 5)
        return w->temperature_jump > 0 ? "气温骤升" : "气温骤降";
    for (int i = 0; i < 3; ++i) {
        int c = i ? w->forecast.days[i-1].weather_code : w->forecast.weather_code;
        if (c >= 95 && c <= 99)
            return i == 2 ? "明天雷雨" : "雷雨";
        if (c == 65 || c == 82)
            return i == 2 ? "明天强降雨" : "强降雨";
        if (c == 66 || c == 67 || c == 56 || c == 57)
            return i == 2 ? "明天冻雨" : "冻雨";
        if (c == 75 || c == 86)
            return i == 2 ? "明天大雪" : "大雪";
    }
    double delta = w->forecast.days[1].maximum_c - w->forecast.days[0].maximum_c;
    if (fabs(delta) >= 8)
        return delta > 0 ? "明天明显升温" : "明天明显降温";
    return "";
}

void hs_weather_refresh(void)
{
    if (worker)
        xTaskNotify(worker, 1, eSetBits);
}
void hs_weather_relocate(void)
{
    if (worker)
        xTaskNotify(worker, 1, eSetBits);
}
