/* SPDX-License-Identifier: MIT */
/* SmartBeaconing (mods/aprs/src/aprs_smart.h), integers only. */
#include "../../aprs/src/aprs_smart.h"
#include "aprs_trig.h"

static uint32_t isqrt64(uint64_t v)
{
    uint64_t r = 0, bit = (uint64_t)1 << 62;
    while (bit > v)
        bit >>= 2;
    while (bit) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)r;
}

static uint32_t uabs(int32_t v) { return v < 0 ? (uint32_t)-v : (uint32_t)v; }

/* metres x 1000 north and east from (la0, lo0) to (la1, lo1); 0 = too far apart (> 22 km) */
static int offset(int32_t la0, int32_t lo0, int32_t la1, int32_t lo1, int32_t *n_mm, int32_t *e_mm)
{
    const int32_t dla = la1 - la0, dlo = lo1 - lo0;
    if (uabs(dla) > 2000000u || uabs(dlo) > 2000000u)
        return 0;
    /* 1e-7 degree of latitude = 11.132 mm; of longitude, that times cos(latitude) */
    *n_mm = dla * 11 + dla * 132 / 1000;
    uint32_t d = uabs((la0 + la1) / 2) / 10000000u;
    if (d > 90u)
        d = 90u;
    const int32_t e = dlo * 11 + dlo * 132 / 1000;
    *e_mm = (int32_t)(((int64_t)e * aprs_cos_q14[d]) >> 14);
    return 1;
}

/* degrees x 10 of the direction (0 north, 900 east) */
static uint32_t bearing10(int32_t n, int32_t e)
{
    const uint32_t an = uabs(n), ae = uabs(e);
    if (!an && !ae)
        return 0;
    const uint32_t lo = an < ae ? an : ae, hi = an < ae ? ae : an;
    const uint32_t q = (uint32_t)(((uint64_t)lo << 12) / hi);   /* 0..4096: lo/hi in 1/4096 */
    const uint32_t i = q >> 6, f = q & 63u;
    uint32_t a = aprs_atan_d10[i];
    if (i < 64u)
        a += (aprs_atan_d10[i + 1u] - a) * f / 64u;              /* 0..450 */
    /* from north, clockwise */
    uint32_t b = an >= ae ? a : 900u - a;                        /* 0..900 in the first quadrant */
    if (n >= 0 && e >= 0)
        return b;
    if (n < 0 && e >= 0)
        return 1800u - b;
    if (n < 0)
        return 1800u + b;
    return (3600u - b) % 3600u;
}

void aprs_motion_add(struct aprs_motion *m, uint32_t t, int32_t lat_e7, int32_t lon_e7, uint32_t valid)
{
    if (!valid) {
        m->n = 0;
        m->ok = 0;
        m->course_ok = 0;
        return;
    }
    if (m->n) {
        const uint32_t last = (m->head + APRS_MOTION_N - 1u) % APRS_MOTION_N;
        const uint32_t dt = t - m->t[last];
        int32_t n, e;
        if (dt == 0u)
            return;                          /* the same second again */
        if (dt > 3u || !offset(m->la[last], m->lo[last], lat_e7, lon_e7, &n, &e)) {
            m->n = 0;                        /* a gap, or too far: start again here */
        } else {
            const uint32_t mm = isqrt64((uint64_t)((int64_t)n * n) + (uint64_t)((int64_t)e * e));
            if (mm / dt * 36u / 1000u > APRS_MOTION_JUMP) {
                m->jumps++;                  /* a bad fix: thrown away, the speed not known for now */
                m->n = 0;
                m->ok = 0;
                m->course_ok = 0;
                return;
            }
        }
    }
    m->t[m->head] = t;
    m->la[m->head] = lat_e7;
    m->lo[m->head] = lon_e7;
    m->head = (m->head + 1u) % APRS_MOTION_N;
    if (m->n < APRS_MOTION_N)
        m->n++;
    /* the speed: the newest against the newest one at least SPAN seconds older; the course:
     * against the newest one at least SPAN seconds older and COURSE_MM away (else not known) */
    m->ok = 0;
    m->course_ok = 0;
    for (uint32_t k = 1; k < m->n; k++) {
        const uint32_t j = (m->head + APRS_MOTION_N - 1u - k) % APRS_MOTION_N;
        const uint32_t dt = t - m->t[j];
        if (dt < APRS_MOTION_SPAN)
            continue;
        int32_t n, e;
        if (!offset(m->la[j], m->lo[j], lat_e7, lon_e7, &n, &e))
            break;
        const uint32_t mm = isqrt64((uint64_t)((int64_t)n * n) + (uint64_t)((int64_t)e * e));
        if (!m->ok) {
            m->kmh10 = (mm * 36u + dt * 500u) / (dt * 1000u);   /* to the nearest 0.1 km/h */
            m->ok = 1;
        }
        if (mm >= APRS_COURSE_MM) {
            m->course = (bearing10(n, e) + 5u) / 10u % 360u;
            m->course_ok = 1;
            break;
        }
    }
}

uint32_t aprs_course_diff(uint32_t a, uint32_t b)
{
    const uint32_t d = a > b ? a - b : b - a;
    return d > 180u ? 360u - d : d;
}

uint32_t aprs_smart_rate(const struct aprs_smart_cfg *c, const struct aprs_motion *m)
{
    const uint32_t v = m->ok ? m->kmh10 : 0u;
    if (v < c->slow_kmh * 10u || v == 0u)
        return c->slow_s;
    if (v > c->fast_kmh * 10u)
        return c->fast_s;
    return c->fast_s * c->fast_kmh * 10u / v;
}

uint32_t aprs_smart_turn(const struct aprs_smart_cfg *c, const struct aprs_motion *m, uint32_t *course_at,
                         uint32_t secs_since)
{
    if (!m->ok || !m->course_ok || m->kmh10 < c->slow_kmh * 10u || m->kmh10 == 0u)
        return 0;
    if (*course_at >= 360u) {                /* the course over positions after the beacon only */
        if (secs_since >= APRS_MOTION_SPAN)
            *course_at = m->course;
        return 0;
    }
    /* integer degrees: "more than min_turn_angle + turn_slope / speed" is "more than its whole part" */
    const uint32_t threshold = c->angle + c->slope * 10u / m->kmh10;
    return aprs_course_diff(m->course, *course_at) > threshold && secs_since > c->turn_s;
}
