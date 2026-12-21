#include "status_stream.h"
#include "cJSON.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    MAX_REPLY_BYTES = 32768U,
    LOG_COUNT = 8U,
    EVENT_COUNT = 12U,
    SCAN_COUNT = 12U,
    LOG_BYTES = 720U,
    EVENT_BYTES = 512U,
    SCAN_BYTES = 192U,
    STOP_AFTER = 2U,
};

typedef struct {
    char data[MAX_REPLY_BYTES];
    size_t used;
    size_t chunks;
    size_t fail_at;
} sink_t;

static bool receive(const char *bytes, size_t length, void *context)
{
    sink_t *sink = context;
    assert(length && length <= STATUS_CHUNK_BYTES);
    assert(sink->used + length < sizeof(sink->data));
    if (++sink->chunks == sink->fail_at)
        return false;
    memcpy(sink->data + sink->used, bytes, length);
    sink->used += length;
    sink->data[sink->used] = '\0';
    return true;
}

static bool add_list(status_stream_t *out, const char *key, size_t count, size_t size)
{
    char line[STATUS_CHUNK_BYTES + 1U];
    assert(size < sizeof(line));
    memset(line, 'a', size);
    line[size] = '\0';
    if (!status_array(out, key))
        return false;
    for (size_t i = 0; i < count; ++i) {
        if (!status_text(out, NULL, line))
            return false;
    }
    return status_end(out);
}

static bool base(status_stream_t *out)
{
    return status_begin(out) && add_list(out, "wifiScan", SCAN_COUNT, SCAN_BYTES) &&
           add_list(out, "bleScan", SCAN_COUNT, SCAN_BYTES) && status_array(out, "empty") &&
           status_end(out) && status_object(out, "emptyObject") && status_end(out) &&
           status_bool(out, "wifiPowerSave", false) && status_number(out, "wifiTxMaxDbm", 19.5) &&
           status_text(out, "key\"\n", "中文\n\t\"\\\x01");
}

static bool diagnostic(status_stream_t *out)
{
    return status_object(out, "chargeDiagnostics") &&
           add_list(out, "history", LOG_COUNT, LOG_BYTES) &&
           add_list(out, "events", EVENT_COUNT, EVENT_BYTES) && status_end(out) && status_end(out);
}

static void check_boundaries(status_stream_t *out, sink_t *sink)
{
    // 每次错开一字节，遍历标点、转义字符串和小数恰好跨块的情况。
    for (size_t n = 0; n < STATUS_CHUNK_BYTES; ++n) {
        *sink = (sink_t){0};
        assert(status_begin(out));
        assert(add_list(out, "p", 1, n / 2U));
        assert(add_list(out, "q", 1, n - n / 2U));
        assert(status_text(out, "key\"\n", "中文\n\t\"\\\x01"));
        assert(status_fixed(out, "A", 3.285f, 3U));
        assert(status_number(out, "watts", 20.552));
        assert(status_end(out));
        cJSON *d = cJSON_ParseWithOpts(sink->data, NULL, true);
        assert(d);
        assert(!strcmp(cJSON_GetObjectItem(d, "key\"\n")->valuestring, "中文\n\t\"\\\x01"));
        assert(cJSON_GetObjectItem(d, "A")->valuedouble == 3.285);
        assert(cJSON_GetObjectItem(d, "watts")->valuedouble == 20.552);
        assert(strlen(cJSON_GetArrayItem(cJSON_GetObjectItem(d, "q"), 0)->valuestring) ==
               n - n / 2U);
        cJSON_Delete(d);
    }
}

static void *forbid_alloc(size_t bytes)
{
    (void)bytes;
    assert(0 && "status must not allocate a cJSON tree");
    return NULL;
}

int main(void)
{
    sink_t a = {0}, b = {0};
    char one[STATUS_CHUNK_BYTES], two[STATUS_CHUNK_BYTES];
    status_stream_t usb = {.data = one, .capacity = sizeof(one), .send = receive, .context = &a};
    status_stream_t http = {.data = two, .capacity = sizeof(two), .send = receive, .context = &b};
    cJSON_Hooks hooks = {.malloc_fn = forbid_alloc};
    cJSON_InitHooks(&hooks);
    assert(base(&usb) && base(&http) && diagnostic(&usb) && diagnostic(&http));
    cJSON_InitHooks(NULL);
    assert(a.chunks > 1 && !strcmp(a.data, b.data));
    cJSON *decoded = cJSON_ParseWithOpts(a.data, NULL, true);
    assert(decoded);
    cJSON *diag = cJSON_GetObjectItem(decoded, "chargeDiagnostics");
    assert(cJSON_GetArraySize(cJSON_GetObjectItem(diag, "history")) == LOG_COUNT);
    assert(cJSON_GetArraySize(cJSON_GetObjectItem(diag, "events")) == EVENT_COUNT);
    assert(cJSON_IsFalse(cJSON_GetObjectItem(decoded, "wifiPowerSave")));
    assert(cJSON_GetObjectItem(decoded, "wifiTxMaxDbm")->valuedouble == 19.5);
    cJSON_Delete(decoded);
    printf("full status %zu bytes, %zu chunks, no cJSON allocations, dual streams OK\n", a.used,
           a.chunks);
    a = (sink_t){.fail_at = STOP_AFTER};
    assert(!base(&usb) && a.chunks == STOP_AFTER);
    check_boundaries(&usb, &a);
    assert(status_begin(&usb) && !add_list(&usb, "tooLong", 1, STATUS_CHUNK_BYTES));
    assert(status_begin(&usb) && !status_number(&usb, NULL, 1));
    assert(status_begin(&usb) && status_array(&usb, "a") && !status_text(&usb, "key", "x"));
    status_stream_t ble = {.data = one, .capacity = sizeof(one)};
    assert(status_begin(&ble) && status_fixed(&ble, "I", 0.021f, 3U) && status_end(&ble));
    assert(!strcmp(ble.data, "{\"I\":0.021}"));
    ble.capacity = ble.used;
    assert(!(status_begin(&ble) && status_fixed(&ble, "I", 0.021f, 3U) && status_end(&ble)));
    puts("all chunk boundaries, failure, retry, size limits and fixed precision OK");
    return 0;
}
