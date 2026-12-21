#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef bool (*status_send_t)(const char *bytes, size_t length, void *context);

// HTTP、USB 分别使用独立缓冲。BLE 在调用者给出的短缓冲中生成完整报文。
enum { STATUS_CHUNK_BYTES = 1024U, STATUS_DEPTH = 6U };
typedef struct {
    char *data;
    size_t capacity, used;
    status_send_t send;
    void *context;
    char closing[STATUS_DEPTH];
    size_t depth;
    bool comma;
} status_stream_t;

bool status_begin(status_stream_t *s);
bool status_object(status_stream_t *s, const char *key);
bool status_array(status_stream_t *s, const char *key);
bool status_end(status_stream_t *s);
bool status_text(status_stream_t *s, const char *key, const char *value);
bool status_number(status_stream_t *s, const char *key, double value);
bool status_bool(status_stream_t *s, const char *key, bool value);
bool status_fixed(status_stream_t *s, const char *key, float value, unsigned digits);
bool station_stream_status(status_stream_t *stream);
