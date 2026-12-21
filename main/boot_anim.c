#include "accessories.h"
#include "device_storage.h"
#include "esp_partition.h"
#include "esp_rom_crc.h"
#include "esp_log.h"
#include "mbedtls/base64.h"
#include "nvs.h"
#include "rom/tjpgd.h"
#include <stdatomic.h>
#include <string.h>

enum {
    SLOT_BYTES = 0x28000U,
    SLOT_COUNT = 2U,
    FLASH_START = 0x3b0000U,
    JPEG_WORK_BYTES = 4096U,
    CLIP_BYTES = SLOT_BYTES,
    CHUNK_BYTES = 432U,
};
extern void power_intro(uint16_t *buffer, unsigned index, int y, int rows);
extern bool station_jpeg_dimensions(const uint8_t *data, size_t n, int *width, int *height);
static const esp_partition_t *area;
static const uint8_t *mapped;
static atomic_uint selected;
static atomic_bool preview;
static atomic_uint completed;
static atomic_bool playing;
static size_t received;
static uint32_t expected_crc;
static unsigned staging;
typedef struct {
    uint32_t slot, crc;
} boot_choice_t;

static const uint8_t *clip(unsigned slot)
{
    return mapped + (slot - 1U) * SLOT_BYTES;
}

static bool get_frame(unsigned slot, unsigned index, const uint8_t **jpeg, uint32_t *size)
{
    const uint8_t *p = clip(slot);
    size_t left = SLOT_BYTES;
    if (index >= BOOT_FRAMES)
        return false;
    for (unsigned i = 0; i <= index; ++i) {
        if (left < sizeof(*size))
            return false;
        memcpy(size, p, sizeof(*size));
        p += sizeof(*size);
        left -= sizeof(*size);
        if (*size == 0 || *size > left)
            return false;
        *jpeg = p;
        p += *size;
        left -= *size;
    }
    return true;
}

static bool verified(boot_choice_t choice)
{
    if (!choice.slot || choice.slot > SLOT_COUNT ||
        esp_rom_crc32_le(0, clip(choice.slot), CLIP_BYTES) != choice.crc)
        return false;
    for (unsigned i = 0; i < BOOT_FRAMES; ++i) {
        const uint8_t *jpeg;
        uint32_t size;
        int width, height;
        if (!get_frame(choice.slot, i, &jpeg, &size) ||
            !station_jpeg_dimensions(jpeg, size, &width, &height) || width != LCD_WIDTH ||
            height != LCD_HEIGHT)
            return false;
    }
    return true;
}

void boot_anim_init(void)
{
    // 保持原分区表及图片文件系统不变。IDF 会拒绝与其他分区重叠的区间。
    esp_err_t err = esp_partition_register_external(NULL, FLASH_START, SLOT_COUNT * SLOT_BYTES,
                                                    "boot_frames", ESP_PARTITION_TYPE_DATA,
                                                    ESP_PARTITION_SUBTYPE_DATA_UNDEFINED, &area);
    const void *data = NULL;
    esp_partition_mmap_handle_t handle;
    if (err == ESP_OK)
        err = esp_partition_mmap(area, 0, area->size, ESP_PARTITION_MMAP_DATA, &data, &handle);
    if (err != ESP_OK) {
        ESP_LOGW("BOOT", "Custom storage unavailable: %s", esp_err_to_name(err));
        return;
    }
    mapped = data;
    nvs_handle_t h;
    err = storage_open("devConfig", NVS_READONLY, &h);
    if (err == ESP_OK) {
        boot_choice_t choice;
        size_t size = sizeof(choice);
        err = nvs_get_blob(h, "bootClip", &choice, &size);
        if (err == ESP_OK && size == sizeof(choice) && verified(choice))
            selected = choice.slot;
        else if (err != ESP_ERR_NVS_NOT_FOUND && err != ESP_OK)
            ESP_LOGW("BOOT", "Read selection failed: %s", esp_err_to_name(err));
        nvs_close(h);
    }
    ESP_LOGI("BOOT", "animation slot=%u", (unsigned)selected);
}

static esp_err_t choose(boot_choice_t choice)
{
    nvs_handle_t h;
    esp_err_t err = storage_open("devConfig", NVS_READWRITE, &h);
    if (err != ESP_OK)
        return err;
    err = nvs_set_blob(h, "bootClip", &choice, sizeof(choice));
    if (err == ESP_OK)
        err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) {
        selected = choice.slot;
        preview = true;
    }
    return err;
}

esp_err_t boot_anim_command(const cJSON *o)
{
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "play"))) {
        preview = true;
        return ESP_OK;
    }
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "reset"))) {
        staging = 0;
        return choose((boot_choice_t){0});
    }
    const cJSON *width = cJSON_GetObjectItemCaseSensitive(o, "width");
    if (!cJSON_IsNumber(width) || width->valuedouble != LCD_WIDTH)
        return ESP_ERR_NOT_SUPPORTED;
    const cJSON *offset = cJSON_GetObjectItemCaseSensitive(o, "offset");
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(o, "data");
    const cJSON *crc = cJSON_GetObjectItemCaseSensitive(o, "crc");
    if (!mapped || !cJSON_IsNumber(offset) || offset->valueint < 0 ||
        offset->valueint != offset->valuedouble || !cJSON_IsString(data) || !cJSON_IsNumber(crc) ||
        !(crc->valuedouble >= 0 && crc->valuedouble <= UINT32_MAX) ||
        crc->valuedouble != (uint32_t)crc->valuedouble)
        return ESP_ERR_INVALID_ARG;
    uint8_t raw[CHUNK_BYTES];
    size_t length;
    if (mbedtls_base64_decode(raw, sizeof(raw), &length, (const uint8_t *)data->valuestring,
                              strlen(data->valuestring)) != 0 ||
        length == 0)
        return ESP_ERR_INVALID_SIZE;
    if (offset->valueint == 0) {
        if (playing || preview)
            return ESP_ERR_INVALID_STATE;
        staging = 0;
        received = 0;
        unsigned next = selected == 1U ? SLOT_COUNT : 1U;
        esp_err_t err = esp_partition_erase_range(area, (next - 1U) * SLOT_BYTES, SLOT_BYTES);
        if (err != ESP_OK)
            return err;
        staging = next;
        expected_crc = (uint32_t)crc->valuedouble;
    }
    if (!staging || (size_t)offset->valueint != received || crc->valuedouble != expected_crc ||
        length > CLIP_BYTES - received)
        return ESP_ERR_INVALID_ARG;
    esp_err_t err = esp_partition_write(area, (staging - 1U) * SLOT_BYTES + received, raw, length);
    if (err != ESP_OK) {
        staging = 0;
        return err;
    }
    received += length;
    if (received < CLIP_BYTES)
        return ESP_OK;
    // 只有整段回读校验通过后才提交新槽位。断电或中途拔线仍播放旧动画。
    boot_choice_t choice = {staging, expected_crc};
    staging = 0;
    return verified(choice) ? choose(choice) : ESP_ERR_INVALID_CRC;
}

bool boot_anim_custom(void)
{
    return selected != 0;
}

bool boot_anim_requested(void)
{
    return atomic_exchange(&preview, false);
}

bool boot_anim_status(status_stream_t *out)
{
    return status_object(out, "bootAnim") && status_number(out, "width", LCD_WIDTH) &&
           status_bool(out, "storage", mapped != NULL) &&
           status_bool(out, "custom", selected != 0) &&
           status_bool(out, "playing", playing || preview) &&
           status_number(out, "completed", completed) && status_end(out);
}

void boot_anim_progress(bool active, bool success)
{
    playing = active;
    if (success)
        ++completed;
}

typedef struct {
    const uint8_t *data;
    uint32_t remaining;
    uint16_t *stripe;
    int top, bottom;
    esp_err_t (*send)(int y, int rows);
    esp_err_t error;
} boot_decode_t;

static UINT get_bytes(JDEC *decoder, BYTE *dst, UINT count)
{
    boot_decode_t *ctx = decoder->device;
    if (count > ctx->remaining)
        count = ctx->remaining;
    if (dst)
        memcpy(dst, ctx->data, count);
    ctx->data += count;
    ctx->remaining -= count;
    return count;
}

static UINT draw_mcu(JDEC *decoder, void *rgb, JRECT *rect)
{
    boot_decode_t *ctx = decoder->device;
    const uint8_t *in = rgb;
    if (rect->right >= LCD_WIDTH || rect->bottom >= LCD_HEIGHT || rect->left > rect->right ||
        rect->top > rect->bottom)
        return 0;
    // ROM 解码器按 MCU 行返回像素。完整一行才发往 LCD，截图只填请求的条带。
    int start = ctx->send ? rect->top : ctx->top;
    if (ctx->send && rect->bottom - start >= LCD_BAND)
        return 0;
    for (int y = rect->top; y <= rect->bottom; ++y) {
        if (y < ctx->top || y >= ctx->bottom) {
            in += (rect->right - rect->left + 1) * 3;
            continue;
        }
        uint16_t *out = ctx->stripe + (y - start) * LCD_WIDTH + rect->left;
        for (int x = rect->left; x <= rect->right; ++x) {
            uint16_t v =
                (uint16_t)(((in[0] & 0xf8U) << 8U) | ((in[1] & 0xfcU) << 3U) | (in[2] >> 3U));
            *out++ = (uint16_t)((v << 8U) | (v >> 8U));
            in += 3;
        }
    }
    if (ctx->send && rect->right == LCD_WIDTH - 1)
        ctx->error = ctx->send(rect->top, rect->bottom - rect->top + 1);
    return ctx->error == ESP_OK;
}

esp_err_t boot_anim_render(uint16_t *stripe, unsigned frame, int y, int rows,
                           esp_err_t (*send)(int y, int rows))
{
    // 与 DMA 条带共用 drawing 锁，预留固定工作区，避免开机时申请 121 KB 帧缓冲。
    static uint32_t scratch[JPEG_WORK_BYTES / sizeof(uint32_t)];
    boot_decode_t ctx = {.stripe = stripe, .top = y, .bottom = y + rows, .send = send};
    unsigned slot = selected;
    if (!slot) {
        while (rows > 0) {
            int n = rows > LCD_BAND ? LCD_BAND : rows;
            power_intro(stripe, frame, y, n);
            if (send) {
                esp_err_t err = send(y, n);
                if (err != ESP_OK)
                    return err;
            } else
                stripe += n * LCD_WIDTH;
            y += n;
            rows -= n;
        }
        return ESP_OK;
    }
    if (!get_frame(slot, frame, &ctx.data, &ctx.remaining))
        return ESP_ERR_INVALID_SIZE;
    JDEC decoder = {0};
    JRESULT result = jd_prepare(&decoder, get_bytes, scratch, sizeof(scratch), &ctx);
    if (result != JDR_OK || decoder.width != LCD_WIDTH || decoder.height != LCD_HEIGHT)
        return ESP_ERR_INVALID_ARG;
    result = jd_decomp(&decoder, draw_mcu, 0);
    if (ctx.error != ESP_OK)
        return ctx.error;
    return result == JDR_OK ? ESP_OK : ESP_FAIL;
}
