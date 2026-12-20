/* SPDX-License-Identifier: MIT */
/* See ac_pos.h. */
#include "ac_pos.h"

static int dig(char c)
{
    return c >= '0' && c <= '9';
}

/* n digits at p as a number, or -1 */
static int32_t num(const char *p, const char *end, uint32_t n)
{
    int32_t v = 0;
    if ((uint32_t)(end - p) < n)
        return -1;
    for (uint32_t i = 0; i < n; i++) {
        if (!dig(p[i]))
            return -1;
        v = v * 10 + (p[i] - '0');
    }
    return v;
}

/* shape 1 at p (the letter): 15 characters */
static int shape1(const char *p, const char *end, int32_t *lat, int32_t *lon)
{
    if (end - p < 15 || p[5] != '.' || (p[7] != 'E' && p[7] != 'W') || p[13] != '.')
        return 0;
    if (end - p > 15 && dig(p[15]))
        return 0;
    int32_t ld = num(p + 1, end, 2), lm = num(p + 3, end, 2), lt = num(p + 6, end, 1);
    int32_t od = num(p + 8, end, 3), om = num(p + 11, end, 2), ot = num(p + 14, end, 1);
    if (ld < 0 || lm < 0 || lt < 0 || od < 0 || om < 0 || ot < 0 || lm > 59 || om > 59)
        return 0;
    /* tenths of a minute -> 1e-5 degree: * 100000 / 600, rounded */
    int32_t la = ld * 100000 + ((lm * 10 + lt) * 500 + 1) / 3;
    int32_t lo = od * 100000 + ((om * 10 + ot) * 500 + 1) / 3;
    if (la > 9000000 || lo > 18000000)
        return 0;
    *lat = p[0] == 'N' ? la : -la;
    *lon = p[7] == 'E' ? lo : -lo;
    return 1;
}

/* digits (1..max) '.' and exactly 3 digits at *pp: the value in 1e-5 degrees, or -1; *pp moves past it */
static int32_t deg3(const char **pp, const char *end, uint32_t max)
{
    const char *p = *pp;
    int32_t d = 0;
    uint32_t n = 0;
    while (p < end && dig(*p) && n < max) {
        d = d * 10 + (*p++ - '0');
        n++;
    }
    if (!n || p >= end || *p != '.')
        return -1;
    int32_t f = num(p + 1, end, 3);
    if (f < 0)
        return -1;
    p += 4;
    if (p < end && dig(*p))
        return -1;
    *pp = p;
    return d * 100000 + f * 100;
}

static int shape2(const char *p, const char *end, int32_t *lat, int32_t *lon)
{
    const char ns = *p++;
    if (p < end && *p == ' ')
        p++;
    int32_t la = deg3(&p, end, 2);
    if (la < 0 || la > 9000000 || p >= end || (*p != ',' && *p != ' '))
        return 0;
    p++;
    if (p >= end || (*p != 'E' && *p != 'W'))
        return 0;
    const char ew = *p++;
    for (int i = 0; i < 2 && p < end && *p == ' '; i++)
        p++;
    int32_t lo = deg3(&p, end, 3);
    if (lo < 0 || lo > 18000000)
        return 0;
    *lat = ns == 'N' ? la : -la;
    *lon = ew == 'E' ? lo : -lo;
    return 1;
}

int ac_pos_find(const char *text, uint32_t len, int32_t *lat_e5, int32_t *lon_e5)
{
    const char *end = text + len;
    for (const char *p = text; p < end; p++) {
        if (*p != 'N' && *p != 'S')
            continue;
        if (shape1(p, end, lat_e5, lon_e5) || shape2(p, end, lat_e5, lon_e5))
            return 1;
    }
    return 0;
}

int ac_pos_parse_deg(const char *s, int32_t limit_deg, int32_t *e5)
{
    int neg = 0;
    int32_t d = 0, f = 0, scale = 10000;
    uint32_t n = 0;
    if (!s)
        return 0;
    if (*s == '-' || *s == '+')
        neg = *s++ == '-';
    for (; dig(*s) && n < 4; s++, n++)
        d = d * 10 + (*s - '0');
    if (!n || dig(*s))
        return 0;
    if (*s == '.') {
        s++;
        for (; dig(*s); s++) {
            f += (*s - '0') * scale;
            scale /= 10;                    /* decimals after the fifth are dropped */
        }
    }
    if (*s || d > limit_deg || (d == limit_deg && f))
        return 0;
    *e5 = neg ? -(d * 100000 + f) : d * 100000 + f;
    return 1;
}
