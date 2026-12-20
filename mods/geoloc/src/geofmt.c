// SPDX-License-Identifier: MIT
/* The geoloc screen's pure conversions (no SDK): degrees*1e7 <-> the
 * project locator (6 characters), text -> degrees*1e7, and the distance /
 * bearing values to their texts. The same code that used to be in ui.c,
 * so the screen shows the same things (the host test tests/host/test_fmt.c
 * checks it against tools/geodata/meshcode.py and the Python rules). */
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "geofmt.h"

/* "35.98256" / "-138.21244" (degrees) -> e7 (degrees * 10^7, half-up at
 * the 7th digit). The '-' is only valid at the start. Integer arithmetic
 * only, so it may run anywhere; the entry screen and the settings (main.c
 * get_query_point) both read their texts with it. More than three digits
 * before the point is no latitude or longitude (and a long row of digits
 * would overflow the value): refused. The range (+/-90, +/-180) is the
 * caller's check. Returns 0 ok, -1 not a point. */
int parse_deg(const char *s, long long *out)
{
    long long ip = 0, fp = 0;
    int dot = 0, nd = 0, sign = 0;
    for (; *s; s++) {
        if (*s == '.') {
            dot = 1;
        } else if (*s >= '0' && *s <= '9') {
            int d = *s - '0';
            if (!dot) {
                ip = ip * 10 + d;
                if (ip > 999)
                    return -1;
            } else {
                if (nd < 7)
                    fp = fp * 10 + d;
                else if (d >= 5)
                    fp++;
                nd++;
            }
        } else if (*s == '-' && ip == 0 && fp == 0 && !dot) {
            sign = 1;
        } else {
            return -1;
        }
    }
    while (nd < 7) {
        fp *= 10;
        nd++;
    }
    if (fp >= 10000000LL) {
        fp -= 10000000LL;
        ip++;
    }
    *out = (sign ? -1 : 1) * (ip * 10000000LL + fp);
    return 0;
}

/* the project locator (tools/geodata/meshcode.py locator, 6 characters,
 * e.g. "PM95ex"), from degrees*1e7. Integer arithmetic, identical to the
 * Fraction arithmetic there: the 2-letter field is 20 x 10 degrees from
 * 90S/180W, the 2-digit square 2 x 1 degrees, the 2-letter sub-square
 * 1/6 x 1/24 degrees.  out is 7 bytes (6 characters + NUL). */
void latlon_to_grid(long long lat_e7, long long lon_e7, char out[7])
{
    long long la = lat_e7 + 900000000LL;
    long long lo = lon_e7 + 1800000000LL;
    uint32_t a = (uint32_t)(lo / 200000000LL);
    uint32_t b = (uint32_t)(la / 100000000LL);
    if (a > 17) a = 17;
    if (b > 17) b = 17;
    out[0] = (char)('A' + a);
    out[1] = (char)('A' + b);
    lo -= (long long)a * 200000000LL;
    la -= (long long)b * 100000000LL;
    a = (uint32_t)(lo / 20000000LL);
    b = (uint32_t)(la / 10000000LL);
    if (a > 9) a = 9;
    if (b > 9) b = 9;
    out[2] = (char)('0' + a);
    out[3] = (char)('0' + b);
    lo -= (long long)a * 20000000LL;
    la -= (long long)b * 10000000LL;
    a = (uint32_t)(lo * 12LL / 10000000LL);
    b = (uint32_t)(la * 24LL / 10000000LL);
    if (a > 23) a = 23;
    if (b > 23) b = 23;
    out[4] = (char)('a' + a);
    out[5] = (char)('a' + b);
    out[6] = 0;
}

/* the grid's cell centre (degrees*1e7), the double arithmetic of the
 * entry screen's spec (D-3c): lon = (g[0]-'A')*20 + (g[2]-'0')*2 +
 * (g[4]-'a')*(5.0/60) + 2.5/60 - 180, lat = (g[1]-'A')*10 +
 * (g[3]-'0')*1 + (g[5]-'a')*(2.5/60) + 1.25/60 - 90; the result is
 * rounded to the nearest 10^-7 degree (floor(x + 0.5): a cast alone cuts
 * toward zero, one too high for every centre south of the equator or west
 * of Greenwich).  Returns 0 ok, -1 when a
 * character is outside its set (g[0],g[1] 'A'..'R'; g[2],g[3] '0'..'9';
 * g[4],g[5] 'a'..'x'). */
int grid_to_latlon(const char g[6], long long *lat_e7, long long *lon_e7)
{
    if (g[0] < 'A' || g[0] > 'R' || g[1] < 'A' || g[1] > 'R' ||
        g[2] < '0' || g[2] > '9' || g[3] < '0' || g[3] > '9' ||
        g[4] < 'a' || g[4] > 'x' || g[5] < 'a' || g[5] > 'x')
        return -1;
    double lon = (double)(g[0] - 'A') * 20.0 + (double)(g[2] - '0') * 2.0 +
                 (double)(g[4] - 'a') * (5.0 / 60.0) + 2.5 / 60.0 - 180.0;
    double lat = (double)(g[1] - 'A') * 10.0 + (double)(g[3] - '0') * 1.0 +
                 (double)(g[5] - 'a') * (2.5 / 60.0) + 1.25 / 60.0 - 90.0;
    *lon_e7 = (long long)floor(lon * 10000000.0 + 0.5);
    *lat_e7 = (long long)floor(lat * 10000000.0 + 0.5);
    return 0;
}

/* a degrees*1e7 value as "DD.DDDDD" / "DDD.DDDDD" (the absolute value,
 * 5 decimals, truncated; the N/S or E/W letter is the caller's), written
 * to out and NUL-terminated; returns the NUL. 32-bit arithmetic only:
 * every point the module holds is in range (|lat| <= 9e8, |lon| <= 1.8e9,
 * both < 2^32), so no 64-bit division helper is needed. Moved here from
 * ui.c (put_deg5) so the host test checks it (tests/test_geofmt.py). */
char *fmt_deg5(char *out, long long e7)
{
    uint32_t v = (uint32_t)(e7 < 0 ? -e7 : e7);
    uint32_t ip = v / 10000000u, fp = v % 10000000u, d = 1000000u;
    char *p = out;
    if (ip >= 100u)
        *p++ = (char)('0' + ip / 100u), ip %= 100u;
    *p++ = (char)('0' + ip / 10u);
    *p++ = (char)('0' + ip % 10u);
    *p++ = '.';
    for (int i = 0; i < 5; i++)
        *p++ = (char)('0' + fp / d), fp %= d, d /= 10u;
    *p = 0;
    return p;
}

/* "X.Xkm" (0.1 km, rounded) or "NNNm" under 100 m, written to out */
void fmt_km(char *out, double m)
{
    char t[8];
    int n = 0;
    if (m < 100.0) {
        uint32_t v = (uint32_t)(m + 0.5);
        do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
        while (n) *out++ = t[--n];
        strcpy(out, "m");
        return;
    }
    uint32_t km10 = (uint32_t)(m / 100.0 + 0.5);
    /* "D.Dkm": the integral part (km10/10, leading zero included) then
     * the point, then the fractional digit (km10%10) */
    uint32_t ip = km10 / 10u;
    do { t[n++] = (char)('0' + ip % 10u); ip /= 10u; } while (ip);
    while (n) *out++ = t[--n];
    *out++ = '.';
    *out++ = (char)('0' + km10 % 10u);
    strcpy(out, "km");
}

/* great-circle distance in metres between two points (degrees * 1e7):
 * the haversine, R = 6371 km, the same arithmetic (same order) as the
 * near-point distances in geotab.c (dist_bearing), so the radio's
 * requery threshold and the PC test agree. Double precision. */
double geo_dist_m(long long lat1_e7, long long lon1_e7,
                 long long lat2_e7, long long lon2_e7)
{
    const double R = 6371000.0;
    double lat1 = (double)lat1_e7 / 1e7;
    double lon1 = (double)lon1_e7 / 1e7;
    double lat2 = (double)lat2_e7 / 1e7;
    double lon2 = (double)lon2_e7 / 1e7;
    double p1 = lat1 * (M_PI / 180.0);
    double p2 = lat2 * (M_PI / 180.0);
    double dl = (lon2 - lon1) * (M_PI / 180.0);
    double s1 = sin((p2 - p1) / 2.0);
    double s2 = sin(dl / 2.0);
    double c1 = cos(p1), c2 = cos(p2);
    double a = s1 * s1 + c1 * c2 * s2 * s2;
    double sa = sqrt(a);
    if (sa > 1.0)
        sa = 1.0;
    return 2.0 * R * asin(sa);
}

/* "DDDdeg" (the nearest whole degree, mod 360), written to out */
void fmt_bearing(char *out, double brg)
{
    uint32_t d = (uint32_t)(brg + 0.5) % 360u;
    char t[6];
    int n = 0;
    do { t[n++] = (char)('0' + d % 10u); d /= 10u; } while (d);
    while (n) *out++ = t[--n];
    strcpy(out, "deg");
}
