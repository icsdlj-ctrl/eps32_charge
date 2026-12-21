#include "hs_events.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// USGS timestamps use UTC regardless of the configured weather timezone.
static int64_t utc(const char *s)
{
    int y, m, d, h, n, sec;
    if (strlen(s) < 20 || s[strlen(s)-1] != 'Z' ||
        sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d", &y, &m, &d, &h, &n, &sec) != 6 ||
        y < 2020 || y > 2099 || m < 1 || m > 12 || d < 1 || h < 0 || h > 23 ||
        n < 0 || n > 59 || sec < 0 || sec > 59)
        return 0;
    const int days[] = {31,28 + (y % 4 == 0),31,30,31,30,31,31,30,31,30,31};
    if (d > days[m-1])
        return 0;
    int total = (y-1970)*365 + (y-1969)/4 + d - 1;
    for (int i = 0; i < m-1; i++)
        total += days[i];
    return (int64_t)total * 86400 + h*3600 + n*60 + sec;
}

static void row(hs_feed_t *f)
{
    char *s = f->line;
    if (!f->header) {
        const char prefix[] = "time,latitude,longitude,depth,mag,";
        f->header = strncmp(s, prefix, sizeof(prefix)-1) == 0;
        f->failed = !f->header;
        return;
    }
    if (!strstr(s, ",earthquake,"))
        return;
    char *p = strchr(s, ',');
    if (!p)
        return;
    *p++ = 0;
    int64_t t = utc(s);
    if (!t || t > f->now || f->now - t > 86400)
        return;
    double v[4];
    for (int i = 0; i < 4; ++i) {
        char *end;
        v[i] = strtod(p, &end);
        if (p == end || *end != ',' || !isfinite(v[i]))
            return;
        p = end + 1;
    }
    if (fabs(v[0]) > 90 || fabs(v[1]) > 180 || v[3] < 4.5 || v[3] > 10)
        return;
    const double rad = .017453292519943295;
    double a = sin((v[0] - f->lat)*rad/2), b = sin((v[1] - f->lon)*rad/2);
    double q = a*a + cos(f->lat*rad)*cos(v[0]*rad)*b*b;
    int km = (int)(12742 * asin(sqrt(fmin(1.0, q))) + .5);
    bool local = km <= 800;
    // Prefer regional reports. Otherwise show the strongest worldwide for context.
    if (!f->best.epoch || (local && !f->best.nearby) ||
        (local == f->best.nearby && (v[3] > f->best.magnitude + .001 ||
         (fabs(v[3]-f->best.magnitude) < .001 && t > f->best.epoch))))
        f->best = (hs_quake_t){t, (float)v[3], km, local};
}

void hs_feed_bytes(hs_feed_t *f, const char *data, size_t count)
{
    for (size_t i = 0; i < count && !f->failed; ++i) {
        if (data[i] == '\n') {
            f->line[f->used] = 0;
            if (f->used)
                row(f);
            f->used = 0;
        } else if (f->used < sizeof(f->line)-1)
            f->line[f->used++] = data[i];
        else
            f->failed = true;
    }
}
