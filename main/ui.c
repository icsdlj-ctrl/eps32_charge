/* Native-size fonts with 4-bit coverage and lightweight vector weather icons. */
#include "station.h"
#include "charge_diagnostics.h"
#include "charge_log.h"
#include "font.h"
#include "hs_weather.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#ifdef ESP_PLATFORM
#include "jpeg_decoder.h"
#endif
static uint16_t *frame;
static int clip_right = LCD_WIDTH;
static int view_y, view_h = LCD_HEIGHT, stride = LCD_WIDTH;
static hs_weather_snapshot_t frame_weather;
static const unsigned WHITE = 0xeaf2f8, MUTED = 0x94aabd, DIM = 0x637e91;
static uint16_t color(unsigned c)
{
    uint16_t v = ((c >> 8) & 0xf800) | ((c >> 5) & 0x7e0) | ((c >> 3) & 31);
    return (v << 8) | (v >> 8);
}
static void pixel(int x, int y, unsigned c)
{
    if (x >= 0 && x < clip_right && x < LCD_WIDTH && y >= view_y && y < view_y + view_h)
        frame[(y - view_y) * stride + x] = color(c);
}
static void alpha(int x, int y, unsigned c, int a)
{
    if (a <= 0 || x < 0 || x >= clip_right || x >= LCD_WIDTH || y < view_y || y >= view_y + view_h)
        return;
    if (a >= 15) {
        pixel(x, y, c);
        return;
    }
    uint16_t old = frame[(y - view_y) * stride + x];
    old = (old << 8) | (old >> 8);
    unsigned r = (old >> 11) & 31, g = (old >> 5) & 63, b = old & 31;
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    r = (r * (15 - a) + ((c >> 16) & 255) * a + 7) / 15;
    g = (g * (15 - a) + ((c >> 8) & 255) * a + 7) / 15;
    b = (b * (15 - a) + (c & 255) * a + 7) / 15;
    pixel(x, y, (r << 16) | (g << 8) | b);
}
static void rectangle(int x, int y, int w, int h, unsigned c)
{
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++)
            pixel(xx, yy, c);
}
static void gradient(unsigned c)
{
    for (int y = view_y; y < view_y + view_h; y++) {
        unsigned r = ((c >> 16) & 255) * (130 - y / 2) / 100,
                 g = ((c >> 8) & 255) * (130 - y / 2) / 100, b = (c & 255) * (130 - y / 2) / 100;
        rectangle(0, y, stride, 1, (r << 16) | (g << 8) | b);
    }
}
static void rounded(int x, int y, int w, int h, float radius, unsigned c, int opacity)
{
    for (int yy = y; yy < y + h; yy++) {
        if (yy < view_y || yy >= view_y + view_h)
            continue;
        for (int xx = x; xx < x + w; xx++) {
            float dx = fmaxf(fmaxf(x + radius - .5f - xx, xx - (x + w - radius - .5f)), 0);
            float dy = fmaxf(fmaxf(y + radius - .5f - yy, yy - (y + h - radius - .5f)), 0);
            int a =
                (int)(fminf(1, fmaxf(0, radius + .5f - sqrtf(dx * dx + dy * dy))) * opacity + .5f);
            alpha(xx, yy, c, a);
        }
    }
}
static void circle(float cx, float cy, float radius, unsigned c)
{
    for (int y = (int)floorf(cy - radius - 1); y <= ceilf(cy + radius + 1); y++)
        for (int x = (int)floorf(cx - radius - 1); x <= ceilf(cx + radius + 1); x++) {
            float dx = x - cx, dy = y - cy;
            alpha(x, y, c,
                  (int)(fminf(1, fmaxf(0, radius + .5f - sqrtf(dx * dx + dy * dy))) * 15 + .5f));
        }
}
static void line(float ax, float ay, float bx, float by, float width, unsigned c)
{
    float vx = bx - ax, vy = by - ay, length = vx * vx + vy * vy;
    for (int y = (int)floorf(fminf(ay, by) - width); y <= ceilf(fmaxf(ay, by) + width); y++)
        for (int x = (int)floorf(fminf(ax, bx) - width); x <= ceilf(fmaxf(ax, bx) + width); x++) {
            float t = length > 0 ? fminf(1, fmaxf(0, ((x - ax) * vx + (y - ay) * vy) / length)) : 0;
            float dx = x - (ax + t * vx), dy = y - (ay + t * vy);
            alpha(
                x, y, c,
                (int)(fminf(1, fmaxf(0, width * .5f + .5f - sqrtf(dx * dx + dy * dy))) * 15 + .5f));
        }
}
static unsigned next_utf8(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s;
    unsigned c = *p++;
    if ((c & 0xe0) == 0xc0 && (*p & 0xc0) == 0x80)
        c = ((c & 31) << 6) | (*p++ & 63);
    else if ((c & 0xf0) == 0xe0 && p[0] && p[1] && (p[0] & 0xc0) == 0x80 && (p[1] & 0xc0) == 0x80) {
        c = ((c & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63);
        p += 2;
    }
    *s = (const char *)p;
    return c;
}
static int measure(const char *s, station_font_t f)
{
    int w = 0;
    while (*s) {
        const station_glyph_t *g = station_glyph(next_utf8(&s), f);
        if (g)
            w += g->advance;
    }
    return w;
}
static int text(int x, int y, const char *s, station_font_t f, unsigned c)
{
    while (*s) {
        const station_glyph_t *g = station_glyph(next_utf8(&s), f);
        if (!g)
            g = station_glyph('?', f);
        if (!g)
            continue;
        if (x + g->advance > clip_right)
            break;
        for (int row = 0; row < g->height; row++)
            for (int col = 0; col < g->width; col++)
                alpha(x + g->left + col, y + g->top + row, c, station_glyph_alpha(g, col, row));
        x += g->advance;
    }
    return x;
}
static void centered(int cx, int y, const char *s, station_font_t f, unsigned c)
{
    text(cx - measure(s, f) / 2, y, s, f, c);
}
static const char *condition(int c)
{
    if (c == 0)
        return "晴";
    if (c == 1)
        return "晴间多云";
    if (c == 2)
        return "多云";
    if (c == 3)
        return "阴";
    if (c == 45 || c == 48)
        return "雾";
    if (c >= 51 && c <= 55)
        return "毛毛雨";
    if (c == 56 || c == 57 || c == 66 || c == 67)
        return "冻雨";
    if (c >= 61 && c <= 65)
        return "雨";
    if (c >= 71 && c <= 77)
        return "雪";
    if (c >= 80 && c <= 82)
        return "阵雨";
    if (c == 85 || c == 86)
        return "阵雪";
    if (c >= 95 && c <= 99)
        return "雷雨";
    return "未知";
}
#include "intro_type.h"

// Smoothstep with 4-bit coverage, clamped before and after each reveal.
static int intro_fade(int t, int length)
{
    if (t <= 0)
        return 0;
    if (t >= length)
        return 15;
    int cube = length * length * length;
    return (15 * t * t * (3 * length - 2 * t) + cube / 2) / cube;
}

// Keep fractional wave heights until the final RGB565 blend. Each column
// distributes its coverage over adjacent rows instead of stamping a brush.
void power_intro(uint16_t *buffer, unsigned index, int y, int rows)
{
    frame = buffer;
    view_y = y;
    view_h = rows;
    stride = clip_right = LCD_WIDTH;
    const uint16_t navy = color(0x050d1b);
    for (int n = 0; n < rows * LCD_WIDTH; ++n)
        buffer[n] = navy;

    const int left = (LCD_WIDTH - MARK_WIDTH) / 2;
    // A single local flash. The panel backlight stays at the user's setting.
    static const uint8_t pulse[] = {0, 6, 15, 12, 8, 5, 3, 1};
    int flash = index < sizeof(pulse) ? pulse[index] : 0;
    if (flash) {
        for (int row = y; row < y + rows && row < 90; ++row) {
            int dy = row - 46;
            for (int dx = -42; dx <= 42; ++dx) {
                int a = 42 * 42 - dx * dx - dy * dy;
                if (a > 0) {
                    // Blend straight into the navy base to avoid visible 4-bit rings.
                    unsigned glow = (unsigned)(flash * a * a) / 420000U;
                    pixel(left + 17 + dx, row, 0x050d1b + ((glow / 4) << 16) +
                          (glow << 8) + glow * 7 / 8);
                }
            }
        }
    }
    int t = (int)index;
    for (int row = y; row < y + rows; ++row) {
        int r = row - 23;
        if (r < 0 || r >= MARK_HEIGHT)
            continue;
        for (unsigned j = mark_row[r]; j < mark_row[r + 1]; j += 2) {
            int x = mark_spans[j] >> 7;
            int count = 1 + (mark_spans[j] & 127);
            bool bolt = x < 42;
            unsigned ink = bolt || x >= MARK_SPLIT ? 0x63e4d5 : 0xf2f7ff;
            if (bolt)
                ink += (unsigned)(156 * flash / 15) << 16 |
                       (unsigned)(27 * flash / 15) << 8 | (unsigned)(42 * flash / 15);
            int opacity = bolt ? intro_fade(t + 1, 3) : intro_fade(t - 3 - (x - 42) / 36, 8);
            int coverage = (mark_spans[j + 1] * opacity + 7) / 15;
            for (int k = 0; k < count; ++k)
                alpha(left + x + k, row, ink, coverage);
        }
    }
    if (t <= 8 || y + rows <= 76 || y > 124)
        return;

    // Champagne, sea glass and coral, 120 degrees apart. Fade both ends
    // continuously. Compute just two trig functions per frame on the C3.
    static const unsigned inks[] = {0xffcf80, 0x68dfbd, 0xfa8891};
    static int16_t height[3][LCD_WIDTH];
    static int last = -1;
    if (last != (int)index) {
        float phase = -(float)index * .105f;
        float u = sinf(phase), v = cosf(phase);
        for (int x = 0; x < LCD_WIDTH; x++) {
            float q = (2.f*x - (LCD_WIDTH - 1)) / (LCD_WIDTH - 1);
            float amp = 20.f * (1.f - q*q) * 256.f;
            height[0][x] = (int16_t)(amp * u);
            height[1][x] = (int16_t)(amp * (-.5f*u + .8660254f*v));
            height[2][x] = -height[0][x] - height[1][x];
            float next = .99942206f*u + .03399345f*v;
            v = .99942206f*v - .03399345f*u;
            u = next;
        }
        last = (int)index;
    }
    // Feather the stroke tips over 64 pixels to soften motion between frames.
    int front = (t - 8) * (LCD_WIDTH + 64) / 24;
    for (int x = 0; x < LCD_WIDTH && x < front; ++x) {
        int edge = x < LCD_WIDTH/2 ? x : LCD_WIDTH-1-x;
        int opacity = edge >= 52 ? 15 : edge * 15 / 52;
        opacity = (opacity * intro_fade(front - x, 64) + 7) / 15;
        for (int i = 0; i < 3; ++i) {
            int mid = 100 * 256 + height[i][x];
            int base = mid >> 8;
            if (base < y - 2 || base >= y + rows + 1)
                continue;
            for (int row = base - 1; row <= base + 2; ++row) {
                int weight = 310 - abs(row * 256 - mid);
                if (weight > 0)
                    alpha(x, row, inks[i], (opacity * (weight > 256 ? 256 : weight) + 128) >> 8);
            }
        }
    }
}

static unsigned motion;
static void weather_icon(float x, float y, int code, float size)
{
    if (y + size + 6 < view_y || y - 4 >= view_y + view_h)
        return;
    float k = size / 22;
    if (code == 0 || code == 1 || code == 2) {
        float cx = x + (code ? 8 : 11) * k, cy = y + (code ? 8 : 11) * k;
        float size_k = code ? .76f * k : k;
        circle(cx, cy, 4.5f * size_k, 0xffc54a);
        for (int i = 0; i < 8; i++) {
            float a = i * .78539816f + (motion % 240) * .02617994f;
            float dx = cosf(a) * size_k, dy = sinf(a) * size_k;
            line(cx + dx * 6.6f, cy + dy * 6.6f, cx + dx * 9, cy + dy * 9,
                 1.3f * size_k, 0xffda77);
        }
        if (!code)
            return;
    }
    // Float coordinates keep the cloud silhouette continuous across pixel boundaries.
    x += k * 1.25f * sinf((motion % 64) * .09817477f);
    unsigned cloud = code == 3 ? 0x9eb1c7 : 0xdbe8f4;
    float base = y + (code <= 2 ? 16 : 13) * k;
    float scale = code == 1 ? .77f : 1.f;
    float r = k * scale;
    circle(x + 14*k - 5*r, base, 3.6f*r, cloud);
    circle(x + 14*k, base - 2*r, 4.8f*r, cloud);
    circle(x + 14*k + 4.4f*r, base, 3.2f*r, cloud);
    line(x + 14*k - 4.8f*r, base + .9f*r, x + 14*k + 4.4f*r, base + .9f*r, 5.3f*r, cloud);
    if (code >= 95 && motion % 32 < 8) {
        line(x + 14*k, y + 13*k, x + 10*k, y + 17*k, 2*k, 0xffcf49);
        line(x + 10*k, y + 17*k, x + 14*k, y + 17*k, 2*k, 0xffcf49);
        line(x + 14*k, y + 17*k, x + 11*k, y + 22*k, 2*k, 0xffcf49);
        return;
    }
    if (code >= 51 && code != 71 && code != 73 && code != 75 && code != 77 && code != 85 &&
        code != 86)
        for (int i = 0; i < 3; i++)
            line(x + (8 + i * 5) * k, y + (17 + (motion + i * 2) % 5) * k, x + (7 + i * 5) * k, y + (19 + (motion + i * 2) % 5) * k, 1.1f * k,
                 0x5fbee4);
    if ((code >= 71 && code <= 77) || code == 85 || code == 86)
        for (int i = 0; i < 3; i++)
            circle(x + (8 + i * 5) * k, y + (18 + (motion / 2 + i * 2) % 6) * k, 1 * k, WHITE);
    if (code == 45 || code == 48) {
        line(x + 4 * k, y + 20 * k, x + 19 * k, y + 20 * k, 1 * k, MUTED);
    }
}
bool station_rotate_portrait(uint16_t *buffer)
{
    const size_t pixels = LCD_WIDTH * LCD_HEIGHT;
    uint8_t *visited = calloc((pixels + 7) / 8, 1);
    if (!visited)
        return false;
    for (size_t i = 0; i < pixels; i++) {
        if (visited[i / 8] & (1u << (i % 8)))
            continue;
        size_t current = i;
        uint16_t carried = buffer[i];
        do {
            size_t x = current % LCD_HEIGHT, y = current / LCD_HEIGHT,
                   next = (LCD_HEIGHT - 1 - x) * LCD_WIDTH + y;
            uint16_t displaced = buffer[next];
            buffer[next] = carried;
            carried = displaced;
            visited[current / 8] |= 1u << (current % 8);
            current = next;
        } while (current != i);
    }
    free(visited);
    return true;
}
extern bool station_jpeg_dimensions(const uint8_t *, size_t, int *, int *);
static void background(const station_snapshot_t *s, int page)
{
    unsigned rgb = s->config.skin == 2 ? 0x17120a : s->config.skin == 1 ? 0x061a24 : 0x070c14;
    gradient(rgb);
#ifdef ESP_PLATFORM
    if (s->config.skin == 3 && page != PAGE_WEATHER && page != PAGE_LOG && view_y == 0 && view_h == LCD_HEIGHT) {
        uint8_t *jpeg;
        size_t n;
        int w, h;
        if (station_image_read(page == PAGE_BOOT ? 0 : page == PAGE_CLOCK ? 1 : 2, &jpeg, &n)) {
            if (station_jpeg_dimensions(jpeg, n, &w, &h)) {
                esp_jpeg_image_cfg_t cfg = {.indata = jpeg,
                                            .indata_size = n,
                                            .outbuf = (uint8_t *)frame,
                                            .outbuf_size = LCD_WIDTH * LCD_HEIGHT * 2,
                                            .out_format = JPEG_IMAGE_FORMAT_RGB565,
                                            .out_scale = JPEG_IMAGE_SCALE_0,
                                            .flags.swap_color_bytes = 1};
                esp_jpeg_image_output_t image;
                esp_err_t decoded = esp_jpeg_decode(&cfg, &image);
                if (decoded == ESP_OK && w == LCD_HEIGHT && h == LCD_WIDTH)
                    station_rotate_portrait(frame);
            }
            free(jpeg);
        }
    }
#endif
}

enum {
    PORT_C1 = 0,
    PORT_A1,
    PORT_C2,
    PORT_A2,
    PORT_WIDTH = LCD_WIDTH / STATION_PORTS,
    SHARED_POWER_W = 140U,
    SINGLE_POWER_W = 65U,
    SCALE_MARGIN = 10,
    SCALE_TOP = 109,
    SCALE_BAR_Y = 127,
    SCALE_BAR_ROWS = 4,
    FLOW_CENTER_Y = CHARGE_FLOW_TOP + CHARGE_FLOW_ROWS / 2,
    FLOW_RADIUS = 43,
    FLOW_BOLT_GAP = 10,
    FLOW_STEPS = 48U,
    FLOW_PHASE_OFFSET = 11U,
    FLOW_TAIL = 18,
    FLOW_FLARE = 4,
    FLOW_PULSE = 8,
    GLOW_RADIUS = 11,
};

static unsigned port_color(uint8_t skin, int index)
{
    static const unsigned palette[][STATION_PORTS] = {
        {0x46ebc0, 0xffb958, 0x74baff, 0xff8496},
        {0x53f0e0, 0x84cfff, 0x4be1ff, 0xb2acff},
        {0xffce66, 0xff955a, 0xffdf97, 0xffac80},
    };
    return palette[skin < sizeof(palette) / sizeof(palette[0]) ? skin : 0][index];
}

static bool port_fault(const char *proto)
{
    return !strcmp(proto, "短路") || !strcmp(proto, "过温") || !strcmp(proto, "输入过压") ||
           !strcmp(proto, "CRC失败") || !strcmp(proto, "读数超限");
}

static const char *port_label(const station_port_t *p, bool type_c, bool loaded, bool fault)
{
    if (!p->valid)
        return !strcmp(p->proto, "共用C1") ? "共用C1" : "未检测";
    if (fault)
        return p->proto;
    if (!loaded)
        return "待机";
    if (!strcmp(p->proto, "SW3566")) {
        const char *label = charge_diag_port_label(p->address, type_c);
        return label ? label : "充电中";
    }
    if (!p->proto[0] || !strcmp(p->proto, "在线") || !strcmp(p->proto, "待机") ||
        !strcmp(p->proto, "INA226"))
        return "充电中";
    return p->proto;
}

static void draw_port_header(int x, int index, const station_port_t *p, unsigned ink, bool loaded,
                             bool fault)
{
    static const char *const names[STATION_PORTS] = {"C1", "A1", "C2", "A2"};
    bool type_c = names[index][0] == 'C';
    const char *label = port_label(p, type_c, loaded, fault);
    // 按插口形状区分 Type-C 和 USB-A，使待机通道也能快速辨认。
    if (type_c) {
        rounded(x + 10, 12, 20, 10, 5, ink, 15);
        rounded(x + 12, 14, 16, 6, 3, 0x09131e, 15);
        rectangle(x + 16, 16, 8, 2, ink);
    } else {
        rounded(x + 10, 11, 20, 12, 2, ink, 15);
        rectangle(x + 12, 13, 16, 8, 0x09131e);
        rectangle(x + 14, 14, 12, 3, ink);
    }
    text(x + 35, 11, names[index], FONT_BODY, ink);
    station_font_t font = measure(label, FONT_BODY) <= 44 ? FONT_BODY : FONT_SMALL;
    text(x + PORT_WIDTH - 10 - measure(label, font), 11, label, font, ink);
}

static void draw_port_power(int cx, const station_port_t *p, unsigned ink, bool loaded)
{
    if (!p->valid) {
        centered(cx, 30, "--", FONT_TEMP, DIM);
        return;
    }
    char watts[16];
    int n = snprintf(watts, sizeof(watts), "%.1f", p->power);
    if (n < 0 || (size_t)n >= sizeof(watts))
        return;
    int width = measure(watts, FONT_TEMP) + 3 + measure("W", FONT_BODY);
    int end = text(cx - width / 2, 30, watts, FONT_TEMP, loaded ? WHITE : MUTED);
    text(end + 3, 43, "W", FONT_BODY, ink);
}

static void draw_port_detail(int cx, const station_port_t *p, bool loaded)
{
    char value[16];
    if (!p->valid) {
        centered(cx, 91, "-- V    -- A", FONT_BODY, DIM);
        return;
    }
    unsigned tone = loaded ? WHITE : MUTED;
    int n = snprintf(value, sizeof(value), "%.2fV", p->voltage);
    if (n > 0 && (size_t)n < sizeof(value))
        centered(cx - 24, 91, value, FONT_BODY, tone);
    rectangle(cx, 92, 1, 11, 0x314452);
    n = snprintf(value, sizeof(value), "%.2fA", p->current);
    if (n > 0 && (size_t)n < sizeof(value))
        centered(cx + 24, 91, value, FONT_BODY, tone);
}

static float port_watts(const station_port_t *port)
{
    return port->valid && port->power > 0.0f ? port->power : 0.0f;
}

static void draw_power_scale(const station_snapshot_t *s, int first, int last, unsigned rated_w)
{
    int x = first * PORT_WIDTH + SCALE_MARGIN;
    int width = (last - first + 1) * PORT_WIDTH - 2 * SCALE_MARGIN;
    bool shared = first != last;
    float left_w = port_watts(&s->ports[first]);
    float right_w = shared ? port_watts(&s->ports[last]) : 0.0f;
    // C1 从左、A1 从右共用一条刻度。超量程只在条形图上限幅，保留各口实测值。
    float total_w = left_w + right_w;
    float pixels_per_w = width / fmaxf(total_w, (float)rated_w);
    int filled = (int)(total_w * pixels_per_w + 0.5f);
    int left = (int)(left_w * pixels_per_w + 0.5f);
    int right = filled - left;
    char label[24];
    int n = snprintf(label, sizeof(label), shared ? "共用 %u W" : "%u W", rated_w);
    if (n > 0 && (size_t)n < sizeof(label))
        centered(x + width / 2, SCALE_TOP, label, FONT_BODY, MUTED);
    rectangle(x, SCALE_BAR_Y, width, SCALE_BAR_ROWS, 0x223445);
    if (left > 0)
        rectangle(x, SCALE_BAR_Y, left, SCALE_BAR_ROWS, port_color(s->config.skin, first));
    if (right > 0)
        rectangle(x + width - right, SCALE_BAR_Y, right, SCALE_BAR_ROWS,
                  port_color(s->config.skin, last));
}

static void draw_bolt(int cx, unsigned ink, int pulse)
{
    // 每行记录闪电轮廓的左右边界，避免在屏幕驱动中加载额外位图。
    static const int8_t span[][2] = {
        {2, 4},  {1, 4},  {0, 3},  {-1, 3}, {-2, 2}, {-3, 2}, {-4, 1},  {-5, 1},  {-6, 6},
        {-6, 5}, {-1, 4}, {-1, 3}, {-2, 2}, {-2, 1}, {-3, 0}, {-3, -1}, {-4, -2}, {-4, -3},
    };
    enum { BOLT_HEIGHT = sizeof(span) / sizeof(span[0]) };
    for (int dy = -GLOW_RADIUS; dy <= GLOW_RADIUS; dy++) {
        for (int dx = -GLOW_RADIUS; dx <= GLOW_RADIUS; dx++) {
            int light = GLOW_RADIUS * GLOW_RADIUS - dx * dx - dy * dy;
            if (light > 0)
                alpha(cx + dx, FLOW_CENTER_Y + dy, ink,
                      light * (3 + pulse) / (GLOW_RADIUS * GLOW_RADIUS));
        }
    }
    for (int row = 0; row < BOLT_HEIGHT; row++) {
        int y = FLOW_CENTER_Y + row - BOLT_HEIGHT / 2;
        for (int dx = span[row][0]; dx <= span[row][1]; dx++) {
            pixel(cx + dx, y, ink);
            alpha(cx + dx, y, WHITE, pulse + 2);
        }
    }
}

static void draw_port_flow(int cx, int index, unsigned ink, float watts, unsigned anim)
{
    // 两侧的亮点向中间汇合，亮度沿尾迹递减。速度只表示功率档，不代表电池电量。
    float rated_w = index <= PORT_A1 ? SHARED_POWER_W : SINGLE_POWER_W;
    unsigned speed = watts >= rated_w * 0.5f ? 4U : watts >= rated_w * 0.15f ? 3U : 2U;
    int phase = (int)((anim * speed + (unsigned)index * FLOW_PHASE_OFFSET) % FLOW_STEPS);
    int pulse = FLOW_PULSE - abs(phase - (FLOW_RADIUS - FLOW_BOLT_GAP));
    draw_bolt(cx, ink, pulse > 0 ? pulse : 0);
    for (int dx = FLOW_BOLT_GAP; dx <= FLOW_RADIUS; dx++) {
        int age = (phase + (int)FLOW_STEPS - (FLOW_RADIUS - dx)) % (int)FLOW_STEPS;
        int glow = age < FLOW_TAIL ? FLOW_TAIL - age : 0;
        for (int side = -1; side <= 1; side += 2) {
            int x = cx + side * dx;
            alpha(x, FLOW_CENTER_Y, ink, 4 + glow * 2 / 3);
            for (int spread = 1; spread <= FLOW_FLARE && glow > 0; spread++) {
                int opacity = glow * (FLOW_FLARE + 1 - spread) / 6;
                alpha(x, FLOW_CENTER_Y - spread, ink, opacity);
                alpha(x, FLOW_CENTER_Y + spread, ink, opacity);
            }
            if (age < FLOW_FLARE) {
                alpha(x, FLOW_CENTER_Y, WHITE, 15 - age * 3);
                alpha(x, FLOW_CENTER_Y - age, WHITE, 14 - age * 3);
                alpha(x, FLOW_CENTER_Y + age, WHITE, 14 - age * 3);
            }
        }
    }
}

static void draw_charge(const station_snapshot_t *s, unsigned anim)
{
    bool show_header = view_y < CHARGE_FLOW_TOP;
    bool show_detail = view_y + view_h > CHARGE_FLOW_TOP + CHARGE_FLOW_ROWS;
    bool show_flow =
        view_y < CHARGE_FLOW_TOP + CHARGE_FLOW_ROWS && view_y + view_h > CHARGE_FLOW_TOP;
    for (int i = 0; i < STATION_PORTS; i++) {
        int x = i * PORT_WIDTH;
        int cx = x + PORT_WIDTH / 2;
        const station_port_t *p = &s->ports[i];
        bool fault = port_fault(p->proto);
        bool loaded = station_port_loaded(p) && !fault;
        unsigned ink = fault ? 0xff795d : loaded ? port_color(s->config.skin, i) : DIM;
        clip_right = x + PORT_WIDTH;
        if (i) {
            int end = i == PORT_A1 ? SCALE_TOP - 4 : LCD_HEIGHT - 8;
            rectangle(x, 8, 1, end - 8, 0x243440);
        }
        if (show_header) {
            draw_port_header(x, i, p, ink, loaded, fault);
            draw_port_power(cx, p, ink, loaded);
        }
        if (show_flow) {
            if (loaded)
                draw_port_flow(cx, i, ink, p->power, anim);
            else
                rectangle(cx - FLOW_RADIUS, FLOW_CENTER_Y, FLOW_RADIUS * 2 + 1, 1, 0x263847);
        }
        if (show_detail)
            draw_port_detail(cx, p, loaded);
    }
    clip_right = LCD_WIDTH;
    if (view_y + view_h > SCALE_TOP) {
        draw_power_scale(s, PORT_C1, PORT_A1, SHARED_POWER_W);
        draw_power_scale(s, PORT_C2, PORT_C2, SINGLE_POWER_W);
        draw_power_scale(s, PORT_A2, PORT_A2, SINGLE_POWER_W);
    }
}
static void city_text(int x, int y, int width, const hs_weather_snapshot_t *w)
{
    const char *city = w->config.city[0] ? w->config.city : "IP定位";
    station_font_t font = measure(city, FONT_BODY) <= width ? FONT_BODY : FONT_SMALL;
    int saved = clip_right;
    clip_right = x + width;
    if (measure(city, font) <= width)
        text(x, y, city, font, MUTED);
    else {
        char short_name[56] = {0};
        const char *end = city;
        int used = 0, limit = width - measure("...", font);
        while (*end) {
            const char *next = end;
            const station_glyph_t *g = station_glyph(next_utf8(&next), font);
            if (!g || used + g->advance > limit)
                break;
            used += g->advance;
            end = next;
        }
        size_t n = end - city;
        memcpy(short_name, city, n);
        strcpy(short_name + n, "...");
        text(x, y, short_name, font, MUTED);
    }
    clip_right = saved;
}
static void event_strip(const hs_weather_snapshot_t *w);
static void draw_clock(const station_snapshot_t *s, const struct tm *local, bool valid,
                       unsigned accent)
{
    char b[80];
    if (s->config.skin == 3)
        rounded(4, 4, LCD_WIDTH - 8, LCD_HEIGHT - 8, 14, 0x070c14, 12);
    if (valid)
        strftime(b, sizeof(b), "%H:%M", local);
    else
        strcpy(b, "--:--");
    int clock_end = text(16, 28, b, FONT_CLOCK, WHITE);
    if (valid) {
        snprintf(b, sizeof(b), "%02d", local->tm_sec);
        text(clock_end + 6, 52, b, FONT_BODY, DIM);
        const char *week[] = {"日", "一", "二", "三", "四", "五", "六"};
        snprintf(b, sizeof(b), "%02d.%02d  周%s", local->tm_mon + 1, local->tm_mday,
                 week[local->tm_wday]);
    } else
        strcpy(b, "等待校时");
    text(18, 78, b, FONT_SMALL, MUTED);
    int saved = clip_right;
    clip_right = 236;
    circle(18, 104, 2.4f, s->wifi_connected ? accent : 0x405666);
    text(28, 98, s->wifi_connected && s->wifi_ssid[0] ? s->wifi_ssid : "等待配网", FONT_SMALL,
         MUTED);
    if (s->wifi_connected && s->ip[0])
        text(28, 116, s->ip, FONT_SMALL, DIM);
    clip_right = saved;
    rectangle(248, 22, 1, 100, 0x243240);
    const hs_weather_snapshot_t w = frame_weather;
    if (w.has_data) {
        weather_icon(268, 24, w.forecast.weather_code, 36);
        if (w.stale || w.location_cached)
            circle(302, 28, 2.2f, 0xf5c86b);
        snprintf(b, sizeof(b), "%.1f", w.forecast.temperature_c);
        int end = text(316, 28, b, FONT_TEMP, WHITE);
        text(end + 2, 42, "℃", FONT_BODY, accent);
        city_text(316, 78, 96, &w);
        text(316, 104, condition(w.forecast.weather_code), FONT_SMALL, MUTED);
        if ((w.quake_online && w.quake.nearby && w.quake.epoch) || *hs_weather_notice(&w)) {
            if (motion % 150 < 50)
                event_strip(&w);
        }
    } else
        text(276, 58, s->wifi_connected ? "天气加载中" : "等待配网", FONT_BODY, DIM);
}
static void event_strip(const hs_weather_snapshot_t *w)
{
    const char *notice = hs_weather_notice(w);
    bool report = w->quake.epoch && w->quake.nearby && w->quake.km <= 500 &&
                  (!*notice || (motion / 50) % 2);
    if (!report && !*notice)
        return;
    char b[112];
    unsigned tone = 0x96c5df;
    if (report) {
        time_t when = w->quake.epoch;
        struct tm stamp;
        gmtime_r(&when, &stamp);
        snprintf(b, sizeof(b), "%s周边地震 M%.1f   %d km   %02d/%02d %02d:%02d UTC   USGS",
                 w->quake_online ? "" : "缓存 ",
                 w->quake.magnitude, w->quake.km, stamp.tm_mon + 1, stamp.tm_mday,
                 stamp.tm_hour, stamp.tm_min);
        if (w->quake.nearby)
            tone = 0xffad68;
    } else {
        tone = 0xffab54;
        snprintf(b, sizeof(b), "天气提示   %s   /   预报参考", notice);

    }
    rectangle(0, 120, LCD_WIDTH, 22, 0x102539);
    for (int i = 0; i < 24; ++i) {
        int h = 1 + ((i + motion) % 9 == 0 ? 5 : (i % 3));
        rectangle(10+i, 131-h, 1, 2*h, tone);
    }
    text(44, 124, b, FONT_BODY, tone);
}

static void draw_weather(const station_snapshot_t *s, unsigned accent)
{
    const hs_weather_snapshot_t w = frame_weather;
    char b[72];
    bool loaded = w.has_data;
    if (s->config.skin == 3)
        rounded(4, 4, LCD_WIDTH - 8, LCD_HEIGHT - 8, 14, 0x070c14, 12);
    city_text(16, 16, 114, &w);
    if (loaded) {
        snprintf(b, sizeof(b), "%.1f", w.forecast.temperature_c);
        weather_icon(138, 29, w.forecast.weather_code, 56);
        int end = text(16, 48, b, FONT_TEMP, WHITE);
        text(end + 2, 62, "℃", FONT_BODY, accent);
        text(16, 87, condition(w.forecast.weather_code), FONT_SMALL, MUTED);
        if (w.stale)
            text(96, 87, "缓存", FONT_SMALL, 0xf5c86b);
        if (w.forecast.humidity >= 0)
            snprintf(b, sizeof(b), "RH %d%%", w.forecast.humidity);
        else
            strcpy(b, "RH --");
        text(16, 104, b, FONT_SMALL, MUTED);
        snprintf(b, sizeof(b), "%.0fkm/h", w.forecast.wind_kmh);
        text(96, 104, b, FONT_SMALL, MUTED);
    } else {
        text(16, 48, "--", FONT_TEMP, DIM);
        text(16, 100,
             w.status == HS_WEATHER_WAIT_CLOCK ? "等待校时"
             : w.status == HS_WEATHER_LOCATING ? "正在定位"
             : s->wifi_connected               ? "等待天气"
                                               : "请先联网",
             FONT_SMALL, DIM);
    }
    const char *days[] = {"今天", "明天", "后天"};
    for (int i = 0; i < 3; i++) {
        int center = 250 + i * 68;
        if (i)
            rectangle(center - 34, 24, 1, 96, 0x243240);
        centered(center, 16, days[i], FONT_SMALL, i ? MUTED : accent);
        if (loaded) {
            const hs_weather_day_t *d = &w.forecast.days[i];
            weather_icon(center - 14, 40, d->weather_code, 28);
            snprintf(b, sizeof(b), "%.0f", d->maximum_c);
            centered(center, 77, b, FONT_BODY, WHITE);
            snprintf(b, sizeof(b), "%.0f", d->minimum_c);
            centered(center, 98, b, FONT_SMALL, DIM);
        } else
            centered(center, 70, "--", FONT_SMALL, DIM);
    }
    event_strip(&w);
}
static void draw_log(const charge_log_view_t *v, unsigned accent)
{
    const unsigned warn = 0xff806a;
    if (!v || !v->sequence) {
        centered(LCD_WIDTH / 2, 32, "充电日志", FONT_BODY, accent);
        centered(LCD_WIDTH / 2, 63, v && v->unsaved ? "记录读取异常" : "暂无记录", FONT_BODY, WHITE);
        centered(LCD_WIDTH / 2, 94, "高压接入与结束 / 温度预警 / 故障保护", FONT_SMALL, MUTED);
        return;
    }
    unsigned tone = v->popup ? warn : accent;
    rounded(5, 4, 418, 134, 12, v->popup ? 0x2c1920 : 0x102130, 15);
    rounded(13, 11, 66, 21, 6, v->popup ? 0x803229 : 0x174952, 15);
    centered(46, 15, v->popup ? "故障提醒" : "充电日志", FONT_BODY, WHITE);
    text(89, 15, v->title, FONT_BODY, tone);
    char mark[44];
    if (v->popup)
        snprintf(mark, sizeof(mark), "#%lu", (unsigned long)v->sequence);
    else
        snprintf(mark, sizeof(mark), "#%lu    %u / %u", (unsigned long)v->sequence,
                 v->index + 1U, v->count);
    text(410 - measure(mark, FONT_BODY), 15, mark, FONT_BODY, WHITE);
    rectangle(16, 38, 396, 1, v->popup ? 0x69352c : 0x274459);
    text(18, 46, "之前", FONT_BODY, MUTED);
    text(62, 46, v->before, FONT_BODY, WHITE);
    text(18, 66, "当时", FONT_BODY, tone);
    text(62, 66, v->after, FONT_BODY, WHITE);
    text(18, 88, v->detail, FONT_BODY, MUTED);
    rectangle(16, 109, 396, 1, v->popup ? 0x69352c : 0x274459);
    text(18, 117, v->stamp, FONT_SMALL, MUTED);
    const char *tail = v->unsaved ? "存储异常 / 记录可能丢失" : v->raw;
    text(409 - measure(tail, FONT_SMALL), 117, tail, FONT_SMALL, v->unsaved ? warn : MUTED);
}

void station_render(uint16_t *buffer, const station_snapshot_t *s, int page, const struct tm *local,
                    bool valid, unsigned anim, int origin_y, int rows)
{
    frame = buffer;
    view_y = origin_y;
    view_h = rows;
    clip_right = LCD_WIDTH;
    unsigned accent = s->config.skin == 2 ? 0xf5c86b : 0x68d8ce;
    if ((page == PAGE_CLOCK || page == PAGE_WEATHER) && origin_y == 0) {
        if (hs_weather_get(&frame_weather) != ESP_OK)
            frame_weather.has_data = false;
    }
    motion = anim;
    background(s, page);
    if (s->ota_busy) {
        text(24, 36, "固件升级中", FONT_BODY, accent);
        char b[20];
        snprintf(b, sizeof(b), "%u", s->ota_progress);
        int end = text(24, 72, b, FONT_TEMP, WHITE);
        text(end + 4, 84, "%", FONT_BODY, MUTED);
        rounded(160, 78, 240, 8, 4, 0x213443, 15);
        rounded(160, 78, s->ota_progress * 240 / 100, 8, 4, accent, 15);
    } else if (page == PAGE_BOOT) {
        centered(LCD_WIDTH / 2, 48, "HOLO STATION", FONT_BODY, accent);
        centered(LCD_WIDTH / 2, 88, "IP天气 / 充电监测", FONT_SMALL, MUTED);
    } else if (page == PAGE_LOG)
        draw_log(s->log_view, accent);
    else if (page == PAGE_CHARGE)
        draw_charge(s, anim);
    else if (page == PAGE_WEATHER)
        draw_weather(s, accent);
    else
        draw_clock(s, local, valid, accent);
    if (s->config.tips && s->alert_mode && !(s->log_view && s->log_view->popup)) {
        char line[24];
        unsigned wash = s->alert_mode == 2 ? 0x102018 : 0x24180c;
        rectangle(0, 0, LCD_WIDTH, LCD_HEIGHT, wash);
        centered(LCD_WIDTH / 2, 46, s->alert_mode == 2 ? "已完成" : "请确认", FONT_BODY, WHITE);
        snprintf(line, sizeof(line), "打开 %s", s->alert_source[0] ? s->alert_source : "CURSOR");
        centered(LCD_WIDTH / 2, 82, line, FONT_SMALL, accent);
    }
}

// Reuse the DMA stripe as one packed icon. The drawing mutex protects all UI state.
bool station_weather_tile(uint16_t *buffer, int page, int index, unsigned phase,
                          const station_snapshot_t *s, int *x, int *y, int *size)
{
    bool clock = page == PAGE_CLOCK;
    if (!frame_weather.has_data || (clock && index) || index > 3)
        return false;
    *size = clock ? 48 : index ? 38 : 68;
    *x = clock ? 262 : index ? 231 + (index - 1) * 68 : 132;
    *y = clock ? 18 : index ? 35 : 23;
    frame = buffer;
    clip_right = stride = view_h = *size;
    view_y = *y;
    motion = phase;
    unsigned bg = s->config.skin == 2 ? 0x17120a : s->config.skin == 1 ? 0x061a24 : 0x070c14;
    gradient(bg);
    if (s->config.skin == 3)
        for (int row = 0; row < *size; ++row)
            for (int col = 0; col < *size; ++col)
                alpha(col, *y+row, 0x070c14, 12);
    int code = index ? frame_weather.forecast.days[index-1].weather_code :
                       frame_weather.forecast.weather_code;
    weather_icon(index ? 5 : 6, *y + (index ? 5 : 6), code, clock ? 36 : index ? 28 : 56);
    if (clock && (frame_weather.stale || frame_weather.location_cached))
        circle(40, 28, 2.2f, 0xf5c86b);
    stride = clip_right = LCD_WIDTH;
    return true;
}
