#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int64_t epoch;
    float magnitude;
    int km;
    bool nearby;
} hs_quake_t;

typedef struct {
    hs_quake_t best;
    double best_km;
    double lat, lon;
    int64_t now;
    char line[512];
    size_t used;
    bool header, failed;
} hs_feed_t;

void hs_feed_bytes(hs_feed_t *f, const char *data, size_t count);
