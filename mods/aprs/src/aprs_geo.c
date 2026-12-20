/* SPDX-License-Identifier: MIT */
/* Copied from mods/acars/src/ac_geo.* (this repository), names changed to aprs_geo_*. */
/* See aprs_geo.h. One degree of latitude is taken as 111.2 km (the mean
 * radius 6371 km gives 111.195). */
#include "aprs_geo.h"
#include "aprs_geo_tab.h"

#define FAR_E5 2000000                      /* 20 degrees */

int32_t aprs_geo_cos(uint32_t deg)
{
    deg %= 360u;
    if (deg > 180u)
        deg = 360u - deg;
    return deg <= 90u ? aprs_cos90[deg] : -aprs_cos90[180u - deg];
}

int32_t aprs_geo_sin(uint32_t deg)
{
    return aprs_geo_cos(deg % 360u + 270u);
}

int aprs_geo_vec(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2, int32_t *dx, int32_t *dy)
{
    int32_t dlat = lat2 - lat1, dlon = lon2 - lon1;
    if (dlon > 18000000)
        dlon -= 36000000;
    else if (dlon < -18000000)
        dlon += 36000000;
    if (dlat > FAR_E5 || dlat < -FAR_E5 || dlon > FAR_E5 || dlon < -FAR_E5)
        return -1;
    /* cos of the middle latitude, between the table's whole degrees */
    int32_t mid = (lat1 + lat2) / 2;
    if (mid < 0)
        mid = -mid;
    if (mid > 8999999)
        mid = 8999999;
    int32_t d = mid / 100000, f = mid % 100000 / 1000;          /* degrees, hundredths */
    int32_t c = aprs_cos90[d] + (aprs_cos90[d + 1] - aprs_cos90[d]) * f / 100;
    /* 1e-4 degree = 11.12 m: 1112 / 10000 of 100 m */
    *dy = (dlat / 10) * 1112 / 10000;
    *dx = ((dlon / 80) * c >> 11) * 1112 / 10000;               /* (dlon / 10 / 8) * c / 2^11 = dlon_e4 * c / 2^14 */
    return 0;
}

static uint32_t isqrt(uint32_t v)
{
    uint32_t r = 0, b = 1u << 30;
    while (b > v)
        b >>= 2;
    for (; b; b >>= 2) {
        if (v >= r + b) {
            v -= r + b;
            r = (r >> 1) + b;
        } else {
            r >>= 1;
        }
    }
    return r;
}

uint32_t aprs_geo_km(int32_t dx, int32_t dy)
{
    return (isqrt((uint32_t)(dx * dx) + (uint32_t)(dy * dy)) + 5u) / 10u;
}

uint32_t aprs_geo_bearing(int32_t dx, int32_t dy)
{
    uint32_t ax = (uint32_t)(dx < 0 ? -dx : dx), ay = (uint32_t)(dy < 0 ? -dy : dy);
    if (!ax && !ay)
        return 0;
    /* the angle from the nearer axis: atan(small / large), 0..45 degrees, in tenths */
    uint32_t lo = ax < ay ? ax : ay, hi = ax < ay ? ay : ax;
    uint32_t q = lo * 1024u / hi;                               /* 0..1024 (lo, hi < 2^17 here) */
    uint32_t i = q / 32u, f = q % 32u;
    uint32_t t = i >= 32u ? (uint32_t)aprs_atan32[32] : (uint32_t)aprs_atan32[i] + (uint32_t)(aprs_atan32[i + 1] - aprs_atan32[i]) * f / 32u;
    uint32_t a = ax < ay ? t : 900u - t;                        /* from north toward east, 0..900 */
    uint32_t b = dy >= 0 ? (dx >= 0 ? a : 3600u - a) : (dx >= 0 ? 1800u - a : 1800u + a);
    return (b + 5u) / 10u % 360u;
}
