#include "hs_events.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define ROW(t,lat,m) t "," lat ",113.57,10," m ",mb,12,10,0,0,us,id,t,place,earthquake,0\n"
int main(void)
{
    hs_feed_t f = {.lat=22.27,.lon=113.57,.now=1735689600};
    const char *data = "time,latitude,longitude,depth,mag,magType\n"
        ROW("2024-12-31T23:00:00.000Z","50","6.1")
        ROW("2024-12-31T23:59:59.000Z","22.27","4.6")
        ROW("2024-12-25T23:59:59.000Z","22.27","7.5")
        ROW("2025-01-02T23:59:59.000Z","22.27","7.5")
        ROW("2024-12-31T23:59:59.000Z","NaN","8")
        ROW("2024-12-31T23:59:59.000Z","50","7.0");
    for (; *data; data++)
        hs_feed_bytes(&f,data,1);
    assert(f.header && !f.failed && f.best.nearby && f.best.km == 0);
    assert(f.best.epoch == f.now-1 && f.best.magnitude == 4.6f);
    hs_feed_t radius = {.lat=0,.lon=113.57,.now=f.now};
    const char outside[] = "time,latitude,longitude,depth,mag,magType\n"
        ROW("2024-12-31T23:00:00.000Z","4.497","8.1");
    hs_feed_bytes(&radius, outside, sizeof(outside)-1);
    assert(!radius.best.epoch); // 500.05 km rounds to 500, but must be excluded.
    const char inside[] = ROW("2024-12-31T22:00:00.000Z","4.496","7.1");
    hs_feed_bytes(&radius, inside, sizeof(inside)-1);
    assert(radius.best.epoch && radius.best.km == 500);
    const char near[] = ROW("2024-12-31T21:00:00.000Z","1","4.7")
        ROW("2024-12-31T23:00:00.000Z","2","8.5");
    hs_feed_bytes(&radius, near, sizeof(near)-1);
    assert(radius.best.km == 111 && radius.best.magnitude == 4.7f);
    for (int i=0;i<520;i++)
        hs_feed_bytes(&f,"x",1);
    assert(f.failed);
    puts("USGS chunking, coordinates, timestamps, selection and size checks passed");
    return 0;
}
