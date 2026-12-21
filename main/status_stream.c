#include "status_stream.h"
#include "cJSON.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static bool flush(status_stream_t *s)
{
    if (!s->send || !s->used || !s->send(s->data, s->used, s->context))
        return false;
    s->used = 0;
    return true;
}

static bool put(status_stream_t *s, char value)
{
    if (s->used == s->capacity && !flush(s))
        return false;
    s->data[s->used++] = value;
    return true;
}

// cJSON 负责字符串转义和数字编码。标量放不下时仅发送此前完整的字节。
static bool scalar(status_stream_t *s, cJSON *item)
{
    size_t room = s->capacity - s->used;
    if (!room || !cJSON_PrintPreallocated(item, s->data + s->used, (int)room, false)) {
        if (!flush(s) || !cJSON_PrintPreallocated(item, s->data, (int)s->capacity, false))
            return false;
    }
    s->used += strlen(s->data + s->used);
    return true;
}

static bool member(status_stream_t *s, const char *key)
{
    // 对象成员一定有键，数组元素一定没有键。
    if (!s->depth || (s->closing[s->depth - 1] == '}') != (key != NULL))
        return false;
    if (s->comma && !put(s, ','))
        return false;
    s->comma = true;
    cJSON name = {.type = cJSON_String, .valuestring = (char *)key};
    return !key || (scalar(s, &name) && put(s, ':'));
}

bool status_begin(status_stream_t *s)
{
    if (!s || !s->data || !s->capacity)
        return false;
    s->used = 0;
    s->depth = 1;
    s->closing[0] = '}';
    s->comma = false;
    return put(s, '{');
}

static bool open_group(status_stream_t *s, const char *key, char open, char close)
{
    if (s->depth == STATUS_DEPTH || !member(s, key) || !put(s, open))
        return false;
    s->closing[s->depth++] = close;
    s->comma = false;
    return true;
}

bool status_object(status_stream_t *s, const char *key)
{
    return open_group(s, key, '{', '}');
}

bool status_array(status_stream_t *s, const char *key)
{
    return open_group(s, key, '[', ']');
}

bool status_end(status_stream_t *s)
{
    if (!s->depth || !put(s, s->closing[s->depth - 1]))
        return false;
    s->depth--;
    s->comma = true;
    if (s->depth)
        return true;
    if (s->send)
        return flush(s);
    if (s->used == s->capacity)
        return false;
    s->data[s->used] = '\0';
    return true;
}

bool status_text(status_stream_t *s, const char *key, const char *value)
{
    cJSON item = {.type = cJSON_String, .valuestring = (char *)value};
    return value && member(s, key) && scalar(s, &item);
}

bool status_number(status_stream_t *s, const char *key, double value)
{
    cJSON item = {.type = cJSON_Number};
    cJSON_SetNumberValue(&item, value);
    return member(s, key) && scalar(s, &item);
}

bool status_bool(status_stream_t *s, const char *key, bool value)
{
    cJSON item = {.type = value ? cJSON_True : cJSON_False};
    return member(s, key) && scalar(s, &item);
}

// BLE 保留原来的两位电压/功率与三位电流，不调用占用较大栈的浮点格式化。
bool status_fixed(status_stream_t *s, const char *key, float value, unsigned digits)
{
    enum { VOLT_DIGITS = 2U, AMP_DIGITS = 3U };
    if (digits != VOLT_DIGITS && digits != AMP_DIGITS)
        return false;
    int64_t factor = digits == AMP_DIGITS ? 1000 : 100;
    if (!isfinite(value) || fabsf(value) > 100000)
        value = 0;
    int64_t v = (int64_t)llroundf(value * factor);
    uint64_t absolute = v < 0 ? (uint64_t)-v : (uint64_t)v;
    char text[24];
    int n = snprintf(text, sizeof(text), "%s%llu.%0*llu", v < 0 ? "-" : "",
                     (unsigned long long)(absolute / factor), (int)digits,
                     (unsigned long long)(absolute % factor));
    cJSON item = {.type = cJSON_Raw, .valuestring = text};
    return n > 0 && (size_t)n < sizeof(text) && member(s, key) && scalar(s, &item);
}
