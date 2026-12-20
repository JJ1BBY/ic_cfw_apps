// SPDX-License-Identifier: MIT
/* The geoloc screen's pure conversions (no SDK): degrees*1e7 <-> the
 * project locator (6 characters), text -> degrees*1e7, and the distance /
 * bearing values to their texts. Host-testable (tests/host/test_fmt.c). */
#ifndef GEOLOC_GEOFMT_H
#define GEOLOC_GEOFMT_H

#include <stdint.h>

/* the project locator (6 characters, e.g. "PM95ex"), from degrees*1e7;
 * out is 7 bytes (6 characters + NUL) */
void latlon_to_grid(long long lat_e7, long long lon_e7, char out[7]);
/* the grid's cell centre (degrees*1e7); 0 ok, -1 when a character is
 * outside its set (g[0],g[1] 'A'..'R'; g[2],g[3] '0'..'9'; g[4],g[5] 'a'..'x') */
int grid_to_latlon(const char g[6], long long *lat_e7, long long *lon_e7);
/* "35.98256" / "-138.21244" (degrees) -> e7 (degrees * 10^7). 0 ok, -1 bad */
int parse_deg(const char *s, long long *out);
/* great-circle distance in metres between two points (degrees * 1e7),
 * haversine with R = 6371 km (the same arithmetic as geotab.c) */
double geo_dist_m(long long lat1_e7, long long lon1_e7,
                 long long lat2_e7, long long lon2_e7);
/* "35.97240" / "138.35880": |e7| as degrees with 5 decimals (truncated),
 * NUL-terminated; returns the NUL. |e7| must be < 2^32 (every real point) */
char *fmt_deg5(char *out, long long e7);
/* "X.Xkm" (0.1 km, rounded) or "NNNm" under 100 m, written to out */
void fmt_km(char *out, double m);
/* "DDDdeg" (nearest whole degree, mod 360), written to out */
void fmt_bearing(char *out, double brg);

#endif
