#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef struct {
    int32_t latitude_e6, longitude_e6;
    char city[48], timezone[64];
} hs_location_t;
/* Parse a bounded ipwho.is response. City names may be UTF-8. */
bool hs_location_parse(const char *body, size_t size, hs_location_t *out);
/* Parse an ip-api.com response. City is the English name used on the screen. */
bool hs_ip_parse(const char *body, size_t size, hs_location_t *out);
/* Parse the first Open-Meteo geocoding result. */
bool hs_geocode_parse(const char *body, size_t size, hs_location_t *out);
