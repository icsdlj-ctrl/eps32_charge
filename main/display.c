/* NV3007 428x142 landscape driver. Pixels are drawn in bands because one
 * RGB565 frame is larger than the ESP32-C3 SPI DMA limit. */
#include "station.h"
#include "accessories.h"
#include "charge_log.h"
#include "font.h"
#include "hs_weather.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "esp_lcd_panel_io.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_attr.h"
#include "jpeg_decoder.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>

/* LCD_BAND is the stripe height in station.h. */

static uint16_t *stripe;
static esp_lcd_panel_io_handle_t lcd_io;
static SemaphoreHandle_t transfer_done;
static SemaphoreHandle_t drawing;
static unsigned boot_frame, boot_count, boot_period_ms;
static int held_band = -1;
static volatile bool charge_locked;
enum {
    DISPLAY_REFRESH_MS = 1000U,
    DISPLAY_US_PER_MS = 1000U,
    DISPLAY_LOG_INTERVAL = 25U,
};
_Static_assert(CHARGE_FLOW_TOP + CHARGE_FLOW_ROWS <= LCD_HEIGHT,
               "Charge animation must fit the display");
_Static_assert(LCD_BAND >= 16, "DMA stripe must fit one JPEG MCU row");

static unsigned charge_frame(void)
{
    return (unsigned)(esp_timer_get_time() / (CHARGE_FLOW_FRAME_MS * DISPLAY_US_PER_MS));
}

static bool any_charging(const station_snapshot_t *s)
{
    for (int i = 0; i < STATION_PORTS; i++) {
        if (station_port_loaded(&s->ports[i]))
            return true;
    }
    return false;
}
static int visible_page(station_snapshot_t *s, charge_log_view_t *view)
{
    int page = s->config.page;
    if (page == PAGE_AUTO) {
        unsigned phase = (unsigned)((esp_timer_get_time() / 1000000) % 20);
        page = phase < 10 ? PAGE_CLOCK : PAGE_WEATHER;
    }
    int64_t now = esp_timer_get_time();
    static int64_t charge_until;
    if (any_charging(s))
        charge_until = now + 2000000;
    // 同一帧的所有 DMA 条带复用同一条日志，避免跨页撕裂。
    charge_log_view(view, false);
    s->log_view = view;
    charge_locked = now < charge_until || view->popup;
    if (view->popup)
        return PAGE_LOG;
    if (charge_locked)
        page = PAGE_CHARGE;
    if (boot_frame < boot_count && !s->ota_busy)
        page = PAGE_BOOT;
    return page;
}
extern bool station_jpeg_dimensions(const uint8_t *, size_t, int *, int *);
static bool IRAM_ATTR on_transfer(esp_lcd_panel_io_handle_t io,
                                  esp_lcd_panel_io_event_data_t *event, void *arg)
{
    (void)io;
    (void)event;
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)arg, &wake);
    return wake == pdTRUE;
}
static volatile bool presenting;
static esp_err_t lcd_cmd(uint8_t command, const void *data, size_t length)
{
    return esp_lcd_panel_io_tx_param(lcd_io, command, data, length);
}
static esp_err_t send_rect(int x, int y, int width, int rows)
{
    if (!stripe || !lcd_io || x < 0 || y < 0 || width <= 0 || rows <= 0 ||
        x + width > LCD_WIDTH || y + rows > LCD_HEIGHT || width * rows > LCD_BAND * LCD_WIDTH)
        return ESP_ERR_INVALID_STATE;
    uint16_t x0 = LCD_GAP_X + x;
    uint16_t x1 = (uint16_t)(x0 + width - 1);
    uint16_t y0 = (uint16_t)(LCD_GAP_Y + y);
    uint16_t y1 = (uint16_t)(y0 + rows - 1);
    uint8_t caset[4] = {x0 >> 8, x0 & 0xff, x1 >> 8, x1 & 0xff};
    uint8_t raset[4] = {y0 >> 8, y0 & 0xff, y1 >> 8, y1 & 0xff};
    esp_err_t err = lcd_cmd(0x2A, caset, 4);
    if (err != ESP_OK)
        return err;
    err = lcd_cmd(0x2B, raset, 4);
    if (err != ESP_OK)
        return err;
    xSemaphoreTake(transfer_done, 0);
    err = esp_lcd_panel_io_tx_color(lcd_io, 0x2C, stripe, (size_t)rows * width * 2);
    if (err != ESP_OK)
        return err;
    if (xSemaphoreTake(transfer_done, pdMS_TO_TICKS(1000)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    return ESP_OK;
}
static esp_err_t send_rows(int y, int rows)
{
    return send_rect(0, y, LCD_WIDTH, rows);
}

static unsigned weather_phase;
static void animate_weather(int page, const station_snapshot_t *s, int64_t start)
{
    _Static_assert(68 * 68 <= LCD_BAND * LCD_WIDTH, "largest weather tile must fit DMA");
    while (esp_timer_get_time() - start < 900000) {
        vTaskDelay(pdMS_TO_TICKS(95));
        if (xSemaphoreTake(drawing, 0) != pdTRUE)
            continue;
        if (presenting) {
            xSemaphoreGive(drawing);
            return;
        }
        int x, y, size;
        unsigned next = weather_phase + 1;
        esp_err_t err = ESP_OK;
        for (int i = 0; i < 4 && station_weather_tile(stripe, page, i, next, s, &x, &y, &size); i++) {
            err = send_rect(x, y, size, size);
            if (err != ESP_OK)
                break;
        }
        if (err == ESP_OK)
            weather_phase = next;
        xSemaphoreGive(drawing);
        if (err != ESP_OK)
            break;
    }
}
static esp_err_t push_held(void)
{
    if (held_band < 0)
        return ESP_OK;
    int rows = LCD_HEIGHT - held_band;
    if (rows > LCD_BAND)
        rows = LCD_BAND;
    esp_err_t err = send_rows(held_band, rows);
    held_band = -1;
    return err;
}
bool station_copy_frame(uint8_t *buffer, size_t offset, size_t n)
{
    const size_t total = (size_t)LCD_WIDTH * LCD_HEIGHT * 2;
    if (!buffer || !stripe || offset + n > total || !drawing ||
        xSemaphoreTake(drawing, pdMS_TO_TICKS(1000)) != pdTRUE)
        return false;
    if (presenting) {
        xSemaphoreGive(drawing);
        return false;
    }
    station_snapshot_t s;
    station_snapshot(&s);
    time_t now = time(NULL);
    struct tm local = {0};
    bool valid = now > 1704067200;
    localtime_r(&now, &local);
    charge_log_view_t log_view;
    int page = visible_page(&s, &log_view);
    unsigned anim = (page == PAGE_CLOCK || page == PAGE_WEATHER) ? weather_phase : charge_frame();
    size_t done = 0;
    while (done < n) {
        size_t pos = offset + done;
        int y = (int)((pos / 2) / LCD_WIDTH);
        int origin = y - y % LCD_BAND;
        int rows = LCD_HEIGHT - origin;
        if (rows > LCD_BAND)
            rows = LCD_BAND;
        if (page == PAGE_BOOT) {
            if (boot_anim_render(stripe, boot_frame, origin, rows, NULL) != ESP_OK) {
                xSemaphoreGive(drawing);
                return false;
            }
        } else
            station_render(stripe, &s, page, &local, valid, anim, origin, rows);
        size_t band = (size_t)origin * LCD_WIDTH * 2;
        size_t have = (size_t)rows * LCD_WIDTH * 2 - (pos - band);
        if (have > n - done)
            have = n - done;
        memcpy(buffer + done, (uint8_t *)stripe + (pos - band), have);
        done += have;
    }
    xSemaphoreGive(drawing);
    return true;
}
bool station_stream_frame(bool (*write)(const uint8_t *data, size_t size, void *ctx), void *ctx)
{
    if (!write || !stripe || !drawing || xSemaphoreTake(drawing, pdMS_TO_TICKS(1000)) != pdTRUE)
        return false;
    if (presenting) {
        xSemaphoreGive(drawing);
        return false;
    }
    station_snapshot_t s;
    station_snapshot(&s);
    time_t now = time(NULL);
    struct tm local = {0};
    bool valid = now > 1704067200;
    localtime_r(&now, &local);
    charge_log_view_t log_view;
    int page = visible_page(&s, &log_view);
    unsigned anim = (page == PAGE_CLOCK || page == PAGE_WEATHER) ? weather_phase : charge_frame();
    bool ok = true;
    for (int y = 0; y < LCD_HEIGHT && ok; y += LCD_BAND) {
        int rows = LCD_HEIGHT - y;
        if (rows > LCD_BAND)
            rows = LCD_BAND;
        if (page == PAGE_BOOT) {
            ok = boot_anim_render(stripe, boot_frame, y, rows, NULL) == ESP_OK;
            if (!ok)
                break;
        } else
            station_render(stripe, &s, page, &local, valid, anim, y, rows);
        size_t n = (size_t)rows * LCD_WIDTH * 2;
        for (size_t sent = 0; sent < n && ok; sent += 1024) {
            size_t chunk = n - sent;
            if (chunk > 1024)
                chunk = 1024;
            ok = write((const uint8_t *)stripe + sent, chunk, ctx);
        }
    }
    xSemaphoreGive(drawing);
    return ok;
}

bool station_present_active(void)
{
    return presenting;
}
void station_present_clear(void)
{
    if (drawing && xSemaphoreTake(drawing, pdMS_TO_TICKS(200)) == pdTRUE) {
        presenting = false;
        held_band = -1;
        xSemaphoreGive(drawing);
        return;
    }
    presenting = false;
    held_band = -1;
}
static esp_err_t present_locked(size_t offset, const uint8_t *data, size_t length, bool flush)
{
    const size_t total = (size_t)LCD_WIDTH * LCD_HEIGHT * 2;
    if (!stripe || !lcd_io || (offset & 1) || (length & 1) || offset + length > total)
        return ESP_ERR_INVALID_ARG;
    if (charge_locked)
        return ESP_OK;
    presenting = true;
    for (size_t i = 0; data && i < length; i += 2) {
        size_t pixel = (offset + i) / 2;
        int y = (int)(pixel / LCD_WIDTH);
        int x = (int)(pixel % LCD_WIDTH);
        int origin = y - y % LCD_BAND;
        if (origin != held_band) {
            esp_err_t err = push_held();
            if (err != ESP_OK)
                return err;
            memset(stripe, 0, (size_t)LCD_WIDTH * LCD_BAND * 2);
            held_band = origin;
        }
        uint8_t *dst = (uint8_t *)stripe + (((y - origin) * LCD_WIDTH + x) * 2);
        dst[0] = data[i + 1];
        dst[1] = data[i];
    }
    if (!flush)
        return ESP_OK;
    return push_held();
}
esp_err_t station_present_write(size_t offset, const uint8_t *data, size_t length, bool flush)
{
    station_snapshot_t snap;
    station_snapshot(&snap);
    if (!snap.config.tips) {
        station_present_clear();
        return ESP_OK;
    }
    if (!drawing || xSemaphoreTake(drawing, pdMS_TO_TICKS(800)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    esp_err_t err = present_locked(offset, data, length, flush);
    xSemaphoreGive(drawing);
    return err;
}
esp_err_t station_present_flush(void)
{
    return station_present_write(0, NULL, 0, true);
}

static void animate_charge(const station_snapshot_t *s, int64_t frame_start_us)
{
    // 两次整屏刷新之间只传输流光所在的行。截图或投屏占用缓冲时跳过这一帧。
    const int64_t end_us = frame_start_us + DISPLAY_REFRESH_MS * DISPLAY_US_PER_MS;
    const int64_t step_us = CHARGE_FLOW_FRAME_MS * DISPLAY_US_PER_MS;
    for (int64_t next_us = frame_start_us + step_us; next_us < end_us; next_us += step_us) {
        int64_t wait_us = next_us - esp_timer_get_time();
        if (wait_us <= 0)
            continue;
        vTaskDelay(pdMS_TO_TICKS((wait_us + DISPLAY_US_PER_MS - 1) / DISPLAY_US_PER_MS));
        if (xSemaphoreTake(drawing, 0) != pdTRUE)
            continue;
        if (presenting || !charge_locked) {
            xSemaphoreGive(drawing);
            return;
        }
        // 24 行流光分两次传输，两段取同一帧号，避免交界处错位。
        unsigned anim = charge_frame();
        const int bottom = CHARGE_FLOW_TOP + CHARGE_FLOW_ROWS;
        esp_err_t err = ESP_OK;
        for (int y = CHARGE_FLOW_TOP; y < bottom && err == ESP_OK; y += LCD_BAND) {
            int rows = bottom - y;
            if (rows > LCD_BAND)
                rows = LCD_BAND;
            station_render(stripe, s, PAGE_CHARGE, NULL, false, anim, y, rows);
            err = send_rows(y, rows);
        }
        xSemaphoreGive(drawing);
        if (err != ESP_OK) {
            ESP_LOGW("LCD", "charge animation: %s", esp_err_to_name(err));
            break;
        }
    }
    int64_t remaining_us = end_us - esp_timer_get_time();
    if (remaining_us > 0)
        vTaskDelay(pdMS_TO_TICKS((remaining_us + DISPLAY_US_PER_MS - 1) / DISPLAY_US_PER_MS));
}

static void begin_intro(void)
{
    bool custom = boot_anim_custom();
    boot_frame = 0;
    boot_count = custom ? BOOT_FRAMES : INTRO_FRAMES;
    boot_period_ms = custom ? BOOT_FRAME_MS : INTRO_FRAME_MS;
    boot_anim_progress(true, false);
}

static void display_task(void *arg)
{
    (void)arg;
    bool panel_on = false;
    unsigned last_brightness = UINT32_MAX;
    uint32_t ticks = 0;
    begin_intro();
    bool boot_ok = true;
    for (;;) {
        station_snapshot_t s;
        station_snapshot(&s);
        time_t now = time(NULL);
        struct tm local = {0};
        bool valid = now > 1704067200;
        localtime_r(&now, &local);
        unsigned brightness = s.config.brightness;
        if (valid && s.config.night_enabled &&
            station_night_window(local.tm_hour * 100 + local.tm_min, s.config.night_start,
                                 s.config.night_stop))
            brightness = s.config.night_brightness;
        if (boot_anim_requested()) {
            begin_intro();
            boot_ok = true;
        }
        charge_log_view_t log_view;
        int page = visible_page(&s, &log_view);
        if (charge_locked)
            presenting = false;
        if (presenting) {
            vTaskDelay(pdMS_TO_TICKS(40));
            continue;
        }
        xSemaphoreTake(drawing, portMAX_DELAY);
        if (charge_locked)
            presenting = false;
        if (presenting) {
            xSemaphoreGive(drawing);
            vTaskDelay(pdMS_TO_TICKS(40));
            continue;
        }
        int64_t frame_start_us = esp_timer_get_time();
        unsigned anim = (page == PAGE_CLOCK || page == PAGE_WEATHER) ? weather_phase : charge_frame();
        esp_err_t e = ESP_OK;
        if (page == PAGE_BOOT) {
            e = boot_anim_render(stripe, boot_frame, 0, LCD_HEIGHT, send_rows);
            boot_ok = boot_ok && e == ESP_OK;
            if (++boot_frame == boot_count) {
                boot_anim_progress(false, boot_ok);
                ESP_LOGI("LCD", "boot animation frames=%u ok=%d", boot_frame, boot_ok);
            }
        } else {
            for (int y = 0; y < LCD_HEIGHT && e == ESP_OK; y += LCD_BAND) {
                int rows = LCD_HEIGHT - y;
                if (rows > LCD_BAND)
                    rows = LCD_BAND;
                station_render(stripe, &s, page, &local, valid, anim, y, rows);
                e = send_rows(y, rows);
            }
        }
        // Each stripe has completed DMA. Never expose uninitialized panel RAM.
        if (e == ESP_OK && !panel_on) {
            e = lcd_cmd(0x29, NULL, 0);
            if (e == ESP_OK) {
                vTaskDelay(pdMS_TO_TICKS(40));
                panel_on = true;
            }
        }
        if (e == ESP_OK && brightness != last_brightness) {
            e = ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, brightness * 8191 / 100);
            if (e == ESP_OK)
                e = ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
            if (e == ESP_OK)
                last_brightness = brightness;
        }
        if (e != ESP_OK)
            ESP_LOGW("LCD", "draw error %s", esp_err_to_name(e));
        xSemaphoreGive(drawing);
        if (page == PAGE_BOOT) {
            int64_t left =
                boot_period_ms * DISPLAY_US_PER_MS - (esp_timer_get_time() - frame_start_us);
            vTaskDelay(left > 0 ? pdMS_TO_TICKS((left + DISPLAY_US_PER_MS - 1) / DISPLAY_US_PER_MS)
                                : 1);
            continue;
        }
        if (++ticks % DISPLAY_LOG_INTERVAL == 0)
            ESP_LOGI("STATION", "page=%d wifi=%d INA=%d%d%d%d free=%lu", page, s.wifi_connected,
                     s.ports[0].valid, s.ports[1].valid, s.ports[2].valid, s.ports[3].valid,
                     (unsigned long)esp_get_free_heap_size());
        if (e == ESP_OK && page == PAGE_CHARGE && !s.ota_busy && !(s.config.tips && s.alert_mode) &&
            any_charging(&s))
            animate_charge(&s, frame_start_us);
        else if (e == ESP_OK && (page == PAGE_CLOCK || page == PAGE_WEATHER) &&
                 !s.ota_busy && !(s.config.tips && s.alert_mode))
            animate_weather(page, &s, frame_start_us);
        else
            vTaskDelay(pdMS_TO_TICKS(DISPLAY_REFRESH_MS));
    }
}
void station_display_hold_dark(void)
{
    // Keep the LCD in reset and the backlight off during storage and USB startup.
    gpio_set_level(LCD_BACKLIGHT, 0);
    gpio_set_level(LCD_RST, 0);
    gpio_config_t pins = {.pin_bit_mask = (1ULL << LCD_BACKLIGHT) | (1ULL << LCD_RST),
                          .mode = GPIO_MODE_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&pins));
}

esp_err_t station_start_display(void)
{
    stripe = heap_caps_malloc(LCD_WIDTH * LCD_BAND * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    transfer_done = xSemaphoreCreateBinary();
    drawing = xSemaphoreCreateMutex();
    if (!stripe || !transfer_done || !drawing)
        return ESP_ERR_NO_MEM;
    spi_bus_config_t bus = {.sclk_io_num = LCD_SCLK,
                            .mosi_io_num = LCD_MOSI,
                            .miso_io_num = -1,
                            .quadwp_io_num = -1,
                            .quadhd_io_num = -1,
                            .max_transfer_sz = LCD_WIDTH * LCD_BAND * 2};
    esp_err_t e = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
    if (e != ESP_OK)
        return e;
    esp_lcd_panel_io_spi_config_t ioc = {.dc_gpio_num = LCD_DC,
                                         .cs_gpio_num = LCD_CS,
                                         .pclk_hz = 20000000,
                                         .lcd_cmd_bits = 8,
                                         .lcd_param_bits = 8,
                                         .spi_mode = 0,
                                         .trans_queue_depth = 1,
                                         .on_color_trans_done = on_transfer,
                                         .user_ctx = transfer_done};
    e = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &ioc, &lcd_io);
    if (e != ESP_OK)
        return e;
    gpio_set_level(LCD_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(LCD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));
    /* 2.79-inch 142x428 NV3007 vendor sequence, then landscape MADCTL 0xA0 (180 degrees from 0x70). */
    static const uint8_t vendor[] = {
        0xff, 1, 0xa5, 0,    0,    0,    0x9a, 1, 0x08, 0,    0,    0,    0x9b, 1, 0x08, 0,
        0,    0, 0x9c, 1,    0xb0, 0,    0,    0,    0x9d, 1, 0x16, 0,    0,    0,    0x9e, 1,
        0xc4, 0, 0,    0,    0x8f, 2,    0x55, 0x04, 0,    0,    0x84, 1, 0x90, 0,    0,    0,
        0x83, 1, 0x7b, 0,    0,    0,    0x85, 1,    0x33, 0,    0,    0,    0x60, 1, 0x00, 0,
        0,    0, 0x70, 1,    0x00, 0,    0,    0,    0x61, 1,    0x02, 0,    0,    0,    0x71, 1,
        0x02, 0, 0,    0,    0x62, 1,    0x04, 0,    0,    0,    0x72, 1,    0x04, 0,    0,    0,
        0x6c, 1, 0x29, 0,    0,    0,    0x7c, 1,    0x29, 0,    0,    0,    0x6d, 1,    0x31, 0,
        0,    0, 0x7d, 1,    0x31, 0,    0,    0,    0x6e, 1,    0x0f, 0,    0,    0,    0x7e, 1,
        0x0f, 0, 0,    0,    0x66, 1,    0x21, 0,    0,    0,    0x76, 1,    0x21, 0,    0,    0,
        0x68, 1, 0x3a, 0,    0,    0,    0x78, 1,    0x3a, 0,    0,    0,    0x63, 1,    0x07, 0,
        0,    0, 0x73, 1,    0x07, 0,    0,    0,    0x64, 1,    0x05, 0,    0,    0,    0x74, 1,
        0x05, 0, 0,    0,    0x65, 1,    0x02, 0,    0,    0,    0x75, 1,    0x02, 0,    0,    0,
        0x67, 1, 0x23, 0,    0,    0,    0x77, 1,    0x23, 0,    0,    0,    0x69, 1,    0x08, 0,
        0,    0, 0x79, 1,    0x08, 0,    0,    0,    0x6a, 1,    0x13, 0,    0,    0,    0x7a, 1,
        0x13, 0, 0,    0,    0x6b, 1,    0x13, 0,    0,    0,    0x7b, 1,    0x13, 0,    0,    0,
        0x6f, 1, 0x00, 0,    0,    0,    0x7f, 1,    0x00, 0,    0,    0,    0x50, 1,    0x00, 0,
        0,    0, 0x52, 1,    0xd6, 0,    0,    0,    0x53, 1,    0x08, 0,    0,    0,    0x54, 1,
        0x08, 0, 0,    0,    0x55, 1,    0x1e, 0,    0,    0,    0x56, 1,    0x1c, 0,    0,    0,
        0xa0, 3, 0x2b, 0x24, 0x00, 0,    0xa1, 1,    0x87, 0,    0,    0,    0xa2, 1,    0x86, 0,
        0,    0, 0xa5, 1,    0x00, 0,    0,    0,    0xa6, 1,    0x00, 0,    0,    0,    0xa7, 1,
        0x00, 0, 0,    0,    0xa8, 1,    0x36, 0,    0,    0,    0xa9, 1,    0x7e, 0,    0,    0,
        0xaa, 1, 0x7e, 0,    0,    0,    0xb9, 1,    0x85, 0,    0,    0,    0xba, 1,    0x84, 0,
        0,    0, 0xbb, 1,    0x83, 0,    0,    0,    0xbc, 1,    0x82, 0,    0,    0,    0xbd, 1,
        0x81, 0, 0,    0,    0xbe, 1,    0x80, 0,    0,    0,    0xbf, 1,    0x01, 0,    0,    0,
        0xc0, 1, 0x02, 0,    0,    0,    0xc1, 1,    0x00, 0,    0,    0,    0xc2, 1,    0x00, 0,
        0,    0, 0xc3, 1,    0x00, 0,    0,    0,    0xc4, 1,    0x33, 0,    0,    0,    0xc5, 1,
        0x7e, 0, 0,    0,    0xc6, 1,    0x7e, 0,    0,    0,    0xc8, 2,    0x33, 0x33, 0,    0,
        0xc9, 1, 0x68, 0,    0,    0,    0xca, 1,    0x69, 0,    0,    0,    0xcb, 1,    0x6a, 0,
        0,    0, 0xcc, 1,    0x6b, 0,    0,    0,    0xcd, 2,    0x33, 0x33, 0,    0,    0xce, 1,
        0x6c, 0, 0,    0,    0xcf, 1,    0x6d, 0,    0,    0,    0xd0, 1,    0x6e, 0,    0,    0,
        0xd1, 1, 0x6f, 0,    0,    0,    0xab, 2,    0x03, 0x67, 0,    0,    0xac, 2,    0x03, 0x6b,
        0,    0, 0xad, 2,    0x03, 0x68, 0,    0,    0xae, 2,    0x03, 0x6c, 0,    0,    0xb3, 1,
        0x00, 0, 0,    0,    0xb4, 1,    0x00, 0,    0,    0,    0xb5, 1,    0x00, 0,    0,    0,
        0xb6, 1, 0x32, 0,    0,    0,    0xb7, 1,    0x7e, 0,    0,    0,    0xb8, 1,    0x7e, 0,
        0,    0, 0xe0, 1,    0x00, 0,    0,    0,    0xe1, 2,    0x03, 0x0f, 0,    0,    0xe2, 1,
        0x04, 0, 0,    0,    0xe3, 1,    0x01, 0,    0,    0,    0xe4, 1,    0x0e, 0,    0,    0,
        0xe5, 1, 0x01, 0,    0,    0,    0xe6, 1,    0x19, 0,    0,    0,    0xe7, 1,    0x10, 0,
        0,    0, 0xe8, 1,    0x10, 0,    0,    0,    0xea, 1,    0x12, 0,    0,    0,    0xeb, 1,
        0xd0, 0, 0,    0,    0xec, 1,    0x04, 0,    0,    0,    0xed, 1,    0x07, 0,    0,    0,
        0xee, 1, 0x07, 0,    0,    0,    0xef, 1,    0x09, 0,    0,    0,    0xf0, 1,    0xd0, 0,
        0,    0, 0xf1, 1,    0x0e, 0,    0,    0,    0xf9, 1,    0x17, 0,    0,    0,    0xf2, 4,
        0x2c, 0x1b, 0x0b, 0x20, 0xe9, 1, 0x29, 0,    0,    0,    0xec, 1,    0x04, 0,    0,    0,
        0x35, 1, 0x00, 0,    0,    0,    0x44, 2,    0x00, 0x10, 0,    0,    0x46, 1,    0x10, 0,
        0,    0, 0xff, 1,    0x00, 0,    0,    0,    0x3a, 1,    0x05, 0,    0,    0,    0x36, 1,
        0xA0, 0, 0,    0,
    };
    for (size_t i = 0; i < sizeof(vendor); i += 6) {
        e = lcd_cmd(vendor[i], vendor + i + 2, vendor[i + 1]);
        if (e != ESP_OK)
            return e;
    }
    e = lcd_cmd(0x11, NULL, 0);
    if (e != ESP_OK)
        return e;
    vTaskDelay(pdMS_TO_TICKS(120));
    ledc_timer_config_t timer = {.speed_mode = LEDC_LOW_SPEED_MODE,
                                 .timer_num = LEDC_TIMER_1,
                                 .duty_resolution = LEDC_TIMER_13_BIT,
                                 .freq_hz = 4000,
                                 .clk_cfg = LEDC_AUTO_CLK};
    e = ledc_timer_config(&timer);
    if (e != ESP_OK)
        return e;
    ledc_channel_config_t channel = {.gpio_num = LCD_BACKLIGHT,
                                     .speed_mode = LEDC_LOW_SPEED_MODE,
                                     .channel = LEDC_CHANNEL_0,
                                     .timer_sel = LEDC_TIMER_1,
                                     .duty = 0};
    e = ledc_channel_config(&channel);
    if (e != ESP_OK)
        return e;
    ESP_LOGI("LCD", "NV3007 %dx%d SPI MOSI=%d SCLK=%d CS=%d DC=%d RST=%d BL=%d", LCD_WIDTH,
             LCD_HEIGHT, LCD_MOSI, LCD_SCLK, LCD_CS, LCD_DC, LCD_RST, LCD_BACKLIGHT);
    return xTaskCreate(display_task, "display", 8192, NULL, 5, NULL) == pdPASS ? ESP_OK
                                                                               : ESP_ERR_NO_MEM;
}
