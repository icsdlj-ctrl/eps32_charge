#include "accessories.h"
#include "charge_log.h"
#include "device_storage.h"
#include "driver/gpio.h"
#include "driver/temperature_sensor.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include <math.h>
#include <string.h>

enum {
    POWER_MIN_W = 10U,
    POWER_MAX_W = 270U,
    POWER_HYST_W = 5U,
    TEMP_MIN_C = 30U,
    TEMP_MAX_C = 95U,
    TEMP_HYST_C = 5U,
    TEMP_STALE_US = 6000000,
    ESP_SAMPLE_US = 1000000,
    TEST_US = 5000000,
    COOLDOWN_US = 10000000,
    TRIGGER_W = 1U,
    TRIGGER_SW = 2U,
    TRIGGER_ESP = 4U,
    TRIGGER_HOLD = 8U,
    TRIGGER_TEST = 16U
};
typedef struct {
    uint16_t watts;
    uint8_t sw_c, esp_c;
} fan_config_t;

static SemaphoreHandle_t lock;
static temperature_sensor_handle_t sensor;
static fan_config_t config = {80U, 60U, 70U};
static int64_t test_until, cool_since, last_sw, next_esp;
static int32_t die = -1;
static float esp_c = -1, total_w;
static uint8_t demand, reason;
static bool output, io_error;

static bool valid(fan_config_t c)
{
    return c.watts >= POWER_MIN_W && c.watts <= POWER_MAX_W && c.sw_c >= TEMP_MIN_C &&
           c.sw_c <= TEMP_MAX_C && c.esp_c >= TEMP_MIN_C && c.esp_c <= TEMP_MAX_C;
}

esp_err_t fan_init(void)
{
    lock = xSemaphoreCreateMutex();
    if (!lock)
        return ESP_ERR_NO_MEM;
    // GPIO8 低有效，先预装高电平，再使能输出，避免继电器上电误吸合。
    esp_err_t err = gpio_set_level(RELAY_GPIO, 1);
    if (err != ESP_OK)
        return err;
    gpio_config_t pin = {.pin_bit_mask = 1ULL << RELAY_GPIO,
                         .mode = GPIO_MODE_INPUT_OUTPUT,
                         .pull_up_en = GPIO_PULLUP_ENABLE,
                         .intr_type = GPIO_INTR_DISABLE};
    err = gpio_config(&pin);
    if (err != ESP_OK)
        return err;
    nvs_handle_t h;
    err = storage_open("devConfig", NVS_READONLY, &h);
    if (err == ESP_OK) {
        fan_config_t saved;
        size_t size = sizeof(saved);
        err = nvs_get_blob(h, "fanV1", &saved, &size);
        if (err == ESP_OK && size == sizeof(saved) && valid(saved))
            config = saved;
        else if (err != ESP_ERR_NVS_NOT_FOUND)
            ESP_LOGW("FAN", "Invalid fan settings, defaults loaded");
        nvs_close(h);
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW("FAN", "Cannot load fan settings: %s", esp_err_to_name(err));
    }
    temperature_sensor_config_t range = TEMPERATURE_SENSOR_CONFIG_DEFAULT(20, 100);
    err = temperature_sensor_install(&range, &sensor);
    if (err == ESP_OK)
        err = temperature_sensor_enable(sensor);
    if (err != ESP_OK) {
        ESP_LOGW("FAN", "ESP die sensor unavailable: %s", esp_err_to_name(err));
        sensor = NULL;
    }
    return ESP_OK;
}

void fan_sample_temperature(int32_t die_c)
{
    if (die_c > 0 && die_c <= 150) {
        xSemaphoreTake(lock, portMAX_DELAY);
        die = die_c;
        last_sw = esp_timer_get_time();
        xSemaphoreGive(lock);
    }
}

static void update_trigger(uint8_t bit, float actual, int threshold, int hysteresis, bool complete)
{
    if (actual >= threshold)
        demand |= bit;
    else if (complete && actual <= threshold - hysteresis)
        demand &= (uint8_t)~bit;
}

static void control(int64_t now, bool complete)
{
    // 缺测不当成降温。已触发的通道恢复有效读数后才能解除。
    update_trigger(TRIGGER_W, total_w, config.watts, POWER_HYST_W, complete);
    update_trigger(TRIGGER_SW, die, config.sw_c, TEMP_HYST_C, die >= 0);
    update_trigger(TRIGGER_ESP, esp_c, config.esp_c, TEMP_HYST_C, esp_c >= 0);
    if (demand)
        cool_since = now;
    reason = demand;
    if (!demand && cool_since && now - cool_since < COOLDOWN_US)
        reason = TRIGGER_HOLD;
    if (now < test_until)
        reason |= TRIGGER_TEST;
    bool wanted = reason != 0;
    if (wanted != output || io_error) {
        esp_err_t err = gpio_set_level(RELAY_GPIO, wanted ? 0 : 1);
        io_error = err != ESP_OK;
    }
    output = gpio_get_level(RELAY_GPIO) == 0;
    io_error = io_error || output != wanted;
}

void fan_update(const station_snapshot_t *s)
{
    int64_t now = esp_timer_get_time();
    bool complete = true;
    float sum = 0;
    for (size_t i = 0; i < STATION_PORTS; ++i) {
        if (!s->ports[i].valid || !isfinite(s->ports[i].power))
            complete = false;
        else if (s->ports[i].power > 0)
            sum += s->ports[i].power;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    if (now >= next_esp && sensor) {
        next_esp = now + ESP_SAMPLE_US;
        float t;
        esp_c =
            temperature_sensor_get_celsius(sensor, &t) == ESP_OK && isfinite(t) && t > 0 ? t : -1;
    }
    if (now - last_sw > TEMP_STALE_US)
        die = -1;
    total_w = sum;
    control(now, complete);
    int32_t sw_sample = die;
    float esp_sample = esp_c;
    xSemaphoreGive(lock);
    charge_log_temperatures(sw_sample, esp_sample);
}

static bool number(const cJSON *o, const char *key, int min, int max, int *value)
{
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsNumber(j) || j->valuedouble != j->valueint || j->valueint < min ||
        j->valueint > max)
        return false;
    *value = j->valueint;
    return true;
}

esp_err_t fan_command(const cJSON *root)
{
    const cJSON *test = cJSON_GetObjectItemCaseSensitive(root, "fanTest");
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(root, "setFan");
    if (test) {
        if (o || !cJSON_IsBool(test))
            return ESP_ERR_INVALID_ARG;
        xSemaphoreTake(lock, portMAX_DELAY);
        test_until = cJSON_IsTrue(test) ? esp_timer_get_time() + TEST_US : 0;
        xSemaphoreGive(lock);
        return ESP_OK;
    }
    int w, sw, esp;
    if (!number(o, "watts", POWER_MIN_W, POWER_MAX_W, &w) ||
        !number(o, "swC", TEMP_MIN_C, TEMP_MAX_C, &sw) ||
        !number(o, "espC", TEMP_MIN_C, TEMP_MAX_C, &esp))
        return ESP_ERR_INVALID_ARG;
    fan_config_t next = {(uint16_t)w, (uint8_t)sw, (uint8_t)esp};
    nvs_handle_t h;
    esp_err_t err = storage_open("devConfig", NVS_READWRITE, &h);
    if (err != ESP_OK)
        return err;
    err = nvs_set_blob(h, "fanV1", &next, sizeof(next));
    if (err == ESP_OK)
        err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) {
        xSemaphoreTake(lock, portMAX_DELAY);
        config = next;
        xSemaphoreGive(lock);
    }
    return err;
}

bool fan_status(status_stream_t *out)
{
    // 只在持锁期间取样，网络或串口阻塞不能推迟风扇的温控判断。
    if (xSemaphoreTake(lock, portMAX_DELAY) != pdTRUE)
        return false;
    fan_config_t limits = config;
    float watts = total_w, cpu = esp_c;
    int32_t sw = die;
    uint8_t why = reason;
    bool on = output, error = io_error;
    xSemaphoreGive(lock);
    return status_object(out, "fan") && status_number(out, "watts", limits.watts) &&
           status_number(out, "swC", limits.sw_c) && status_number(out, "espC", limits.esp_c) &&
           status_number(out, "power", roundf(watts * 10) / 10) && status_number(out, "die", sw) &&
           status_number(out, "esp", roundf(cpu * 10) / 10) && status_number(out, "reason", why) &&
           status_bool(out, "on", on) && status_bool(out, "error", error) && status_end(out);
}
