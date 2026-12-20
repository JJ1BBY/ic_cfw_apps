/* SPDX-License-Identifier: MIT */
/* RMC: the receiver's speed and course (aprs_nmea.h). */
#include "aprs_nmea.h"

static int hexval(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;              /* some vendors write lower case (NMEA Revealed) */
    return -1;
}

/* "123.456" -> 123456 (thousandths; more decimals cut); -1 empty, -2 not a number or too big */
static int32_t milli(const char *s, uint32_t n)
{
    if (n == 0u)
        return -1;
    int32_t v = 0;
    uint32_t i = 0, ints = 0, fr = 0;
    for (; i < n && s[i] != '.'; i++) {
        if (s[i] < '0' || s[i] > '9' || ++ints > 5u)
            return -2;
        v = v * 10 + (s[i] - '0');
    }
    v *= 1000;
    if (i < n) {
        int32_t scale = 100;
        for (i++; i < n; i++) {
            if (s[i] < '0' || s[i] > '9')
                return -2;
            if (fr++ < 3u) {
                v += (s[i] - '0') * scale;
                scale /= 10;
            }
        }
        if (ints == 0u && fr == 0u)
            return -2;                    /* "." alone */
    }
    return v;
}

static void sentence(struct aprs_nmea *p)
{
    const char *s = p->line;
    const uint32_t n = p->n;
    /* $ ... *hh */
    if (n < 10u || s[0] != '$' || s[n - 3u] != '*') {
        p->bad++;
        return;
    }
    const int h1 = hexval(s[n - 2u]), h2 = hexval(s[n - 1u]);
    uint32_t x = 0;
    for (uint32_t i = 1; i < n - 3u; i++)
        x ^= (uint8_t)s[i];
    if (h1 < 0 || h2 < 0 || x != (uint32_t)(h1 * 16 + h2)) {
        p->bad++;
        return;
    }
    p->lines++;
    if (s[3] != 'R' || s[4] != 'M' || s[5] != 'C' || s[6] != ',')
        return;                           /* any talker (GP, GN, GL, ...): RMC only */
    /* the fields between the commas, up to the '*' */
    uint32_t start[14], len[14], k = 0, a = 7;
    for (uint32_t i = 7; i <= n - 3u && k < 14u; i++)
        if (i == n - 3u || s[i] == ',') {
            start[k] = a;
            len[k] = i - a;
            k++;
            a = i + 1u;
        }
    /* fields 1..: time(0) status(1) lat(2) N(3) lon(4) E(5) speed(6) course(7) date(8) var(9) E(10) mode(11) */
    if (k < 8u) {
        p->bad++;
        return;
    }
    p->rmc++;
    const char st = len[1] == 1u ? s[start[1]] : 0;
    const char mode = k > 11u && len[11] == 1u ? s[start[11]] : 0;
    p->valid = st == 'A' && mode != 'N';
    const int32_t kn = milli(s + start[6], len[6]), deg = milli(s + start[7], len[7]);
    p->speed_ok = p->course_ok = 0;
    if (!p->valid)
        return;
    if (kn >= 0) {
        /* knots x 1.852 = km/h; in 0.1 km/h: thousandths of a knot x 1852 / 100000, to the nearest */
        const uint32_t v = (uint32_t)(((uint64_t)(uint32_t)kn * 1852u + 50000u) / 100000u);
        if (v > APRS_NMEA_MAX_KMH10) {
            p->too_fast++;
            return;                       /* a bad fix: neither its speed nor its course */
        }
        p->kmh10 = v;
        p->speed_ok = 1;
    }
    if (deg >= 0 && deg <= 360000) {
        p->course10 = (uint32_t)(deg + 50) / 100u % 3600u;
        p->course_ok = 1;
    }
}

void aprs_nmea_feed(struct aprs_nmea *p, const char *bytes, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        const char c = bytes[i];
        if (c == '$') {                   /* always a new sentence (a cut one before it is lost) */
            if (p->n && !p->skip)
                p->bad++;
            p->n = 0;
            p->skip = 0;
            p->line[p->n++] = c;
            continue;
        }
        if (c == '\r')
            continue;
        if (c == '\n') {
            if (p->n && !p->skip)
                sentence(p);
            p->n = 0;
            p->skip = 0;
            continue;
        }
        if (p->skip || p->n == 0u)
            continue;                     /* nothing before a '$' */
        if ((uint8_t)c < 0x20u || (uint8_t)c > 0x7Eu || p->n >= APRS_NMEA_LINE) {
            p->skip = 1;                  /* not text, or too long: wait for the next '$' */
            p->bad++;
            continue;
        }
        p->line[p->n++] = c;
    }
}
