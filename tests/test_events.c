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
    for (int i=0;i<520;i++)
        hs_feed_bytes(&f,"x",1);
    assert(f.failed);
    puts("USGS chunking, coordinates, timestamps, selection and size checks passed");
    return 0;
}
