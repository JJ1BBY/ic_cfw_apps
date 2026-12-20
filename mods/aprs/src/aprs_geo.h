/* SPDX-License-Identifier: MIT */
/* Copied from mods/acars/src/ac_geo.* (this repository), names changed to aprs_geo_*. */
/* Distance and bearing between two points, in integers (no floating point,
 * no 64-bit division): the plane through the middle latitude, good for the
 * few hundred kilometres VHF reaches. Points are latitude and longitude in
 * 1e-5 degrees (+ = north / east). tests/test_acars_geo.py gives the
 * difference from the great circle in numbers. */
#ifndef APRS_GEO_H
#define APRS_GEO_H
#include <stdint.h>

/* from point 1 to point 2: east (*dx) and north (*dy) in units of 100 m.
 * 0 = ok; -1 = more than 20 degrees apart in latitude or longitude (not for
 * this arithmetic; nothing VHF reaches) */
int aprs_geo_vec(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2, int32_t *dx, int32_t *dy);
uint32_t aprs_geo_km(int32_t dx, int32_t dy);         /* rounded to a kilometre */
uint32_t aprs_geo_bearing(int32_t dx, int32_t dy);    /* 0..359 degrees, 0 = north, 90 = east; (0, 0) gives 0 */
int32_t aprs_geo_sin(uint32_t deg);                   /* Q14; any angle */
int32_t aprs_geo_cos(uint32_t deg);

#endif
