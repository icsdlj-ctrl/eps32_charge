#include "hs_weather_model.h"
#include "cJSON.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool shallow_json(const char *s, size_t n)
{
    unsigned depth = 0;
    bool quoted = false, escaped = false;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0) return false;
        if (quoted) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') quoted = false;
            else if (c < 0x20) return false;
        } else if (c == '"') quoted = true;
        else if (c == '{' || c == '[') {
            if (++depth > 24) return false;
        } else if (c == '}' || c == ']') {
            if (!depth) return false;
            --depth;
        }
    }
    return !quoted && depth == 0;
}

static const cJSON *field(const cJSON *obj, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(obj, name);
}

static bool number(const cJSON *j, double low, double high, double *out)
{
    if (!cJSON_IsNumber(j) || !isfinite(j->valuedouble) ||
        j->valuedouble < low || j->valuedouble > high) return false;
    *out = j->valuedouble;
    return true;
}

static bool integer(const cJSON *j, int low, int high, int *out)
{
    double n;
    if (!number(j, low, high, &n) || n != (int)n) return false;
    *out = (int)n;
    return true;
}

static bool optional_percent(const cJSON *j, int *out)
{
    if (j == NULL || cJSON_IsNull(j)) { *out = -1; return true; }
    return integer(j, 0, 100, out);
}

static bool date_valid(const char *s)
{
    static const int days[] = {0,31,28,31,30,31,30,31,31,30,31,30,31};
    int y = 0, m = 0, d = 0;
    if (!s || strlen(s) < 10 || s[4] != '-' || s[7] != '-') return false;
    for (int i = 0; i < 10; ++i)
        if (i != 4 && i != 7 && (s[i] < '0' || s[i] > '9')) return false;
    for (int i = 0; i < 4; ++i) y = y * 10 + s[i] - '0';
    m = (s[5]-'0')*10 + s[6]-'0';
    d = (s[8]-'0')*10 + s[9]-'0';
    if (y < 2000 || y > 2199 || m < 1 || m > 12) return false;
    int maxday = days[m] + (m == 2 && y%4 == 0 && (y%100 != 0 || y%400 == 0));
    return d >= 1 && d <= maxday;
}

static bool time_valid(const char *s)
{
    if (!s) return false;
    size_t n = strlen(s);
    if ((n != 16 && n != 19) || !date_valid(s) || s[10] != 'T' || s[13] != ':') return false;
    const int indexes[] = {11,12,14,15};
    for (int i = 0; i < 4; ++i)
        if (s[indexes[i]] < '0' || s[indexes[i]] > '9') return false;
    if ((s[11]-'0')*10 + s[12]-'0' > 23 || (s[14]-'0')*10 + s[15]-'0' > 59) return false;
    if (n == 19 && (s[16] != ':' || s[17] < '0' || s[17] > '5' || s[18] < '0' || s[18] > '9')) return false;
    return true;
}

static bool unit(const cJSON *obj, const char *name, const char *expected)
{
    const cJSON *j = field(obj, name);
    return cJSON_IsString(j) && strcmp(j->valuestring, expected) == 0;
}

static bool next_date(const char *previous, const char *next)
{
    int y, m, d;
    static const int days[] = {0,31,28,31,30,31,30,31,31,30,31,30,31};
    if (sscanf(previous,"%d-%d-%d",&y,&m,&d) != 3) return false;
    int maxday = days[m] + (m == 2 && y%4 == 0 && (y%100 != 0 || y%400 == 0));
    if (++d > maxday) { d = 1; if (++m > 12) { m = 1; ++y; } }
    char expected[11];
    snprintf(expected, sizeof(expected), "%04d-%02d-%02d", y, m, d);
    return strcmp(expected,next) == 0;
}

bool hs_weather_parse(const char *body, size_t size, hs_weather_forecast_t *out)
{
    if (!body || !out || !size || size > HS_WEATHER_JSON_LIMIT || !shallow_json(body,size)) return false;
    char *copy = malloc(size + 1);
    if (!copy) return false;
    memcpy(copy,body,size); copy[size] = 0;
    cJSON *root = cJSON_ParseWithOpts(copy,NULL,1);
    free(copy);
    if (!root) return false;
    hs_weather_forecast_t result = {0};
    bool ok = false;
    const cJSON *cur = field(root,"current"), *daily = field(root,"daily");
    const cJSON *cu = field(root,"current_units"), *du = field(root,"daily_units");
    const cJSON *at = field(cur,"time");
    if (!cJSON_IsObject(cur) || !cJSON_IsObject(daily) || !cJSON_IsString(at) || !time_valid(at->valuestring)) goto done;
    if (!unit(cu,"temperature_2m","\xc2\xb0" "C") ||
        !unit(cu,"wind_speed_10m","km/h") || !unit(cu,"relative_humidity_2m","%") ||
        !unit(du,"temperature_2m_min","\xc2\xb0" "C") || !unit(du,"temperature_2m_max","\xc2\xb0" "C") ||
        !unit(du,"precipitation_probability_max","%")) goto done;
    if (!number(field(cur,"temperature_2m"),-100,100,&result.temperature_c) ||
        !number(field(cur,"wind_speed_10m"),0,500,&result.wind_kmh) ||
        !integer(field(cur,"weather_code"),0,99,&result.weather_code) ||
        !optional_percent(field(cur,"relative_humidity_2m"),&result.humidity)) goto done;
    memcpy(result.observed_at,at->valuestring,strlen(at->valuestring)+1);
    const cJSON *dates = field(daily,"time"), *mins = field(daily,"temperature_2m_min");
    const cJSON *maxs = field(daily,"temperature_2m_max"), *codes = field(daily,"weather_code");
    const cJSON *rains = field(daily,"precipitation_probability_max");
    const cJSON *arrays[] = {dates,mins,maxs,codes,rains};
    for (int j = 0; j < 5; ++j)
        if (!cJSON_IsArray(arrays[j]) || cJSON_GetArraySize(arrays[j]) != HS_WEATHER_DAYS) goto done;
    for (int i = 0; i < HS_WEATHER_DAYS; ++i) {
        hs_weather_day_t *d = &result.days[i];
        const cJSON *date = cJSON_GetArrayItem(dates,i);
        if (!cJSON_IsString(date) || strlen(date->valuestring) != 10 || !date_valid(date->valuestring)) goto done;
        memcpy(d->date,date->valuestring,11);
        if (!number(cJSON_GetArrayItem(mins,i),-100,100,&d->minimum_c) ||
            !number(cJSON_GetArrayItem(maxs,i),-100,100,&d->maximum_c) || d->minimum_c > d->maximum_c ||
            !integer(cJSON_GetArrayItem(codes,i),0,99,&d->weather_code) ||
            !optional_percent(cJSON_GetArrayItem(rains,i),&d->rain_probability)) goto done;
        if (i == 0 && memcmp(d->date,result.observed_at,10) != 0) goto done;
        if (i > 0 && !next_date(result.days[i-1].date,d->date)) goto done;
    }
    *out = result;
    ok = true;
done:
    cJSON_Delete(root);
    return ok;
}

static int sojson_wmo(const cJSON *type)
{
    const char *s = cJSON_IsString(type) ? type->valuestring : "";
    if (!s[0])
        return -1;
    if (strstr(s, "雷"))
        return 95;
    if (strstr(s, "雨夹雪") || strstr(s, "冻雨"))
        return 66;
    if (strstr(s, "阵雨"))
        return 80;
    if (strstr(s, "暴雨") || strstr(s, "大雨"))
        return 65;
    if (strstr(s, "中雨"))
        return 63;
    if (strstr(s, "雨"))
        return 61;
    if (strstr(s, "阵雪"))
        return 85;
    if (strstr(s, "暴雪") || strstr(s, "大雪"))
        return 75;
    if (strstr(s, "中雪"))
        return 73;
    if (strstr(s, "雪"))
        return 71;
    if (strstr(s, "雾") || strstr(s, "霾") || strstr(s, "沙") || strstr(s, "尘"))
        return 45;
    if (strstr(s, "阴"))
        return 3;
    if (strstr(s, "多云"))
        return 2;
    if (strstr(s, "晴"))
        return 0;
    return 2;
}
static bool qq_number(const cJSON *j, double low, double high, double *out)
{
    if (cJSON_IsNumber(j))
        return number(j, low, high, out);
    if (!cJSON_IsString(j) || !j->valuestring[0])
        return false;
    const char *text = j->valuestring;
    while (*text && !((*text >= '0' && *text <= '9') || *text == '-'))
        text++;
    char *end = NULL;
    double value = strtod(text, &end);
    if (end == text || !isfinite(value) || value < low || value > high)
        return false;
    *out = value;
    return true;
}
static double qq_wind(const cJSON *j)
{
    int level = 0;
    static const double kmh[] = {0, 4, 9, 16, 24, 34, 44, 56, 68, 82, 96, 110, 124};
    const char *text = cJSON_IsString(j) ? j->valuestring : "";
    while (*text && (*text < '0' || *text > '9'))
        text++;
    if (sscanf(text, "%d", &level) != 1)
        return 0;
    if (level < 0)
        level = 0;
    if (level > 12)
        level = 12;
    return kmh[level];
}
bool hs_weather_parse_sojson(const char *body, size_t size, hs_weather_forecast_t *out)
{
    if (!body || !out || !size || size > HS_WEATHER_JSON_LIMIT || !shallow_json(body, size))
        return false;
    char *copy = malloc(size + 1);
    if (!copy)
        return false;
    memcpy(copy, body, size);
    copy[size] = 0;
    cJSON *root = cJSON_ParseWithOpts(copy, NULL, 1);
    free(copy);
    if (!root)
        return false;
    hs_weather_forecast_t result = {0};
    bool ok = false;
    const cJSON *status = field(root, "status");
    const cJSON *updated = field(root, "time");
    const cJSON *data = field(root, "data");
    const cJSON *forecast = field(data, "forecast");
    char today[11];
    if (!cJSON_IsNumber(status) || status->valuedouble != 200 || !cJSON_IsObject(data) ||
        !cJSON_IsArray(forecast) || !cJSON_IsString(updated) || strlen(updated->valuestring) < 16 ||
        updated->valuestring[4] != '-' || updated->valuestring[7] != '-' ||
        updated->valuestring[10] != ' ' || updated->valuestring[13] != ':')
        goto done;
    memcpy(today, updated->valuestring, 10);
    today[10] = 0;
    if (!date_valid(today))
        goto done;
    snprintf(result.observed_at, sizeof(result.observed_at), "%.10sT%.5s", updated->valuestring,
             updated->valuestring + 11);
    if (!qq_number(field(data, "wendu"), -100, 100, &result.temperature_c))
        goto done;
    double humidity = 0;
    if (qq_number(field(data, "shidu"), 0, 100, &humidity))
        result.humidity = (int)humidity;
    else
        result.humidity = -1;
    typedef struct {
        char date[11];
        double minimum_c, maximum_c, wind_kmh;
        int weather_code;
    } qq_day_t;
    qq_day_t found[16];
    int count = 0;
    for (const cJSON *day = forecast->child; day && count < 16; day = day->next) {
        const cJSON *date = field(day, "ymd");
        qq_day_t *item = &found[count];
        if (!cJSON_IsObject(day) || !cJSON_IsString(date) || strlen(date->valuestring) != 10 ||
            !date_valid(date->valuestring))
            continue;
        if (!qq_number(field(day, "low"), -100, 100, &item->minimum_c) ||
            !qq_number(field(day, "high"), -100, 100, &item->maximum_c) ||
            item->minimum_c > item->maximum_c)
            continue;
        item->weather_code = sojson_wmo(field(day, "type"));
        item->wind_kmh = qq_wind(field(day, "fl"));
        if (item->weather_code < 0)
            continue;
        memcpy(item->date, date->valuestring, 11);
        count++;
    }
    for (int i = 0; i < count; i++)
        for (int j = i + 1; j < count; j++)
            if (strcmp(found[j].date, found[i].date) < 0) {
                qq_day_t swap = found[i];
                found[i] = found[j];
                found[j] = swap;
            }
    int start = -1;
    for (int i = 0; i < count; i++)
        if (!strcmp(found[i].date, today))
            start = i;
    if (start < 0 || count - start < HS_WEATHER_DAYS)
        goto done;
    for (int i = 0; i < HS_WEATHER_DAYS; i++) {
        if (i && !next_date(found[start + i - 1].date, found[start + i].date))
            goto done;
        memcpy(result.days[i].date, found[start + i].date, 11);
        result.days[i].minimum_c = found[start + i].minimum_c;
        result.days[i].maximum_c = found[start + i].maximum_c;
        result.days[i].weather_code = found[start + i].weather_code;
        result.days[i].rain_probability = -1;
    }
    result.weather_code = found[start].weather_code;
    result.wind_kmh = found[start].wind_kmh;
    *out = result;
    ok = true;
done:
    cJSON_Delete(root);
    return ok;
}

static int cn_wmo(int n)
{
    switch (n) {
    case 0:
        return 0;
    case 1:
        return 2;
    case 2:
        return 3;
    case 3:
        return 80;
    case 4:
    case 5:
        return 95;
    case 6:
    case 19:
        return 66;
    case 7:
        return 61;
    case 8:
    case 21:
        return 63;
    case 9:
    case 10:
    case 11:
    case 12:
    case 22:
    case 23:
    case 24:
    case 25:
        return 65;
    case 13:
        return 85;
    case 14:
        return 71;
    case 15:
    case 26:
        return 73;
    case 16:
    case 17:
    case 27:
    case 28:
        return 75;
    case 18:
    case 20:
    case 29:
    case 30:
    case 31:
    case 53:
        return 45;
    default:
        return 2;
    }
}
static int cn_code(const cJSON *j)
{
    if (cJSON_IsNumber(j) && isfinite(j->valuedouble))
        return cn_wmo((int)j->valuedouble);
    const char *text = cJSON_IsString(j) ? j->valuestring : "";
    while (*text && (*text < '0' || *text > '9'))
        text++;
    if (!*text)
        return -1;
    return cn_wmo(atoi(text));
}
static bool step_date(const char *in, char out[11])
{
    int y, m, d;
    static const int days[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (sscanf(in, "%d-%d-%d", &y, &m, &d) != 3 || m < 1 || m > 12)
        return false;
    int maxday = days[m] + (m == 2 && y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
    if (++d > maxday) {
        d = 1;
        if (++m > 12) {
            m = 1;
            ++y;
        }
    }
    snprintf(out, 11, "%04d-%02d-%02d", y, m, d);
    return date_valid(out);
}
static cJSON *parse_embedded(const char *body, size_t size)
{
    if (!body || !size || size > HS_WEATHER_JSON_LIMIT)
        return NULL;
    const char *start = memchr(body, '{', size);
    if (!start)
        return NULL;
    size_t n = size - (size_t)(start - body);
    char *copy = malloc(n + 1);
    if (!copy)
        return NULL;
    memcpy(copy, start, n);
    copy[n] = 0;
    cJSON *root = cJSON_Parse(copy);
    free(copy);
    return root;
}
bool hs_weather_parse_cn(const char *forecast_body, size_t forecast_size, const char *observe_body,
                         size_t observe_size, hs_weather_forecast_t *out)
{
    cJSON *forecast = parse_embedded(forecast_body, forecast_size);
    cJSON *observe = parse_embedded(observe_body, observe_size);
    if (!forecast || !observe) {
        cJSON_Delete(forecast);
        cJSON_Delete(observe);
        return false;
    }
    hs_weather_forecast_t result = {0};
    bool ok = false;
    const cJSON *stamp = field(forecast, "f0");
    const cJSON *days = field(forecast, "f");
    char today[11], date[11];
    int start = -1, count = 0;
    if (!cJSON_IsString(stamp) || strlen(stamp->valuestring) < 12 || !cJSON_IsArray(days))
        goto done;
    for (int i = 0; i < 12; i++)
        if (stamp->valuestring[i] < '0' || stamp->valuestring[i] > '9')
            goto done;
    snprintf(today, sizeof(today), "%.4s-%.2s-%.2s", stamp->valuestring, stamp->valuestring + 4,
             stamp->valuestring + 6);
    if (!date_valid(today))
        goto done;
    count = cJSON_GetArraySize(days);
    for (int i = 0; i < count; i++) {
        const cJSON *label = field(cJSON_GetArrayItem(days, i), "fj");
        if (cJSON_IsString(label) && !strcmp(label->valuestring, "今天"))
            start = i;
    }
    if (start < 0 || count - start < HS_WEATHER_DAYS)
        goto done;
    memcpy(date, today, sizeof(date));
    for (int i = 0; i < HS_WEATHER_DAYS; i++) {
        const cJSON *day = cJSON_GetArrayItem(days, start + i);
        const cJSON *fi = field(day, "fi");
        char next[11];
        int code = cn_code(field(day, "fa"));
        double rain = -1;
        if (code < 0)
            code = cn_code(field(day, "fb"));
        if (!cJSON_IsObject(day) || !cJSON_IsString(fi) || strlen(fi->valuestring) != 5 ||
            fi->valuestring[2] != '/' || fi->valuestring[0] != date[5] || fi->valuestring[1] != date[6] ||
            fi->valuestring[3] != date[8] || fi->valuestring[4] != date[9] || code < 0)
            goto done;
        if (!qq_number(field(day, "fd"), -100, 100, &result.days[i].minimum_c) ||
            !qq_number(field(day, "fc"), -100, 100, &result.days[i].maximum_c) ||
            result.days[i].minimum_c > result.days[i].maximum_c)
            goto done;
        result.days[i].weather_code = code;
        result.days[i].rain_probability =
            qq_number(field(day, "fk"), 0, 100, &rain) ? (int)rain : -1;
        memcpy(result.days[i].date, date, 11);
        if (i + 1 < HS_WEATHER_DAYS) {
            if (!step_date(date, next))
                goto done;
            memcpy(date, next, sizeof(date));
        }
    }
    if (!qq_number(field(observe, "temp"), -100, 100, &result.temperature_c))
        goto done;
    double humidity = 0;
    if (qq_number(field(observe, "SD"), 0, 100, &humidity) ||
        qq_number(field(observe, "sd"), 0, 100, &humidity))
        result.humidity = (int)humidity;
    else
        result.humidity = -1;
    result.wind_kmh = qq_wind(field(observe, "WS"));
    result.weather_code = cn_code(field(observe, "weathercode"));
    if (result.weather_code < 0)
        result.weather_code = sojson_wmo(field(observe, "weather"));
    if (result.weather_code < 0)
        result.weather_code = result.days[0].weather_code;
    {
        const cJSON *clock = field(observe, "time");
        if (cJSON_IsString(clock) && strlen(clock->valuestring) == 5 && clock->valuestring[2] == ':')
            snprintf(result.observed_at, sizeof(result.observed_at), "%.10sT%.5s", today, clock->valuestring);
        else
            snprintf(result.observed_at, sizeof(result.observed_at), "%.4s-%.2s-%.2sT%.2s:%.2s",
                     stamp->valuestring, stamp->valuestring + 4, stamp->valuestring + 6,
                     stamp->valuestring + 8, stamp->valuestring + 10);
    }
    if (!time_valid(result.observed_at))
        goto done;
    *out = result;
    ok = true;
done:
    cJSON_Delete(forecast);
    cJSON_Delete(observe);
    return ok;
}

bool hs_weather_coordinates_valid(int32_t lat, int32_t lon)
{
    return lat >= -90000000 && lat <= 90000000 && lon >= -180000000 && lon <= 180000000;
}

bool hs_weather_timezone_valid(const char *zone)
{
    if (!zone) return false;
    size_t n = strlen(zone);
    if (!n || n >= 64) return false;
    for (size_t i = 0; i < n; ++i) {
        char c = zone[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '/' || c == '_' || c == '-' || c == '+')) return false;
    }
    return true;
}

const char *hs_weather_condition(int c)
{
    switch(c) {
    case 0: return "晴";
    case 1: return "晴间多云";
    case 2: return "多云";
    case 3: return "阴";
    case 45: case 48: return "雾";
    case 51: case 53: case 55: return "毛毛雨";
    case 56: case 57: return "冻雨";
    case 61: case 63: case 65: return "雨";
    case 66: case 67: return "冻雨";
    case 71: case 73: case 75: case 77: return "雪";
    case 80: case 81: case 82: return "阵雨";
    case 85: case 86: return "阵雪";
    case 95: case 96: case 99: return "雷雨";
    default: return "未知";
    }
}
