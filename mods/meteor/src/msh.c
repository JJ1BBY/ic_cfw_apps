/* SPDX-License-Identifier: MIT */
/* METEOR: SHOWERS.BIN and the rules (msh.h). */
#include <math.h>
#include "msh.h"
#include "sky.h"

static uint32_t u16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static int32_t s16(const uint8_t *p) { return (int32_t)(int16_t)u16(p); }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }

uint32_t msh_crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

int msh_open(struct msh_file *f, const uint8_t *d, uint32_t len)
{
    f->n = 0;
    if (!d || len < MSH_HEAD || d[0] != 'M' || d[1] != 'S' || d[2] != 'H' || d[3] != '1')
        return 0;
    const uint32_t n = u16(d + 6), roff = u32(d + 12), poff = u32(d + 16), npool = u16(d + 10);
    if (u16(d + 4) != 1u || u16(d + 8) != MSH_REC || n == 0 || n > MSH_MAX || roff != MSH_HEAD
        || poff != roff + n * MSH_REC || poff + npool != len || npool == 0 || d[len - 1] != 0)
        return 0;
    if (msh_crc32(d + MSH_HEAD, len - MSH_HEAD) != u32(d + 48))
        return 0;
    for (uint32_t i = 0; i < n; i++)
        if (u16(d + roff + i * MSH_REC + 30) >= npool)
            return 0;
    f->data = d;
    f->len = len;
    f->recs = d + roff;
    f->pool = d + poff;
    f->pool_len = npool;
    f->zhr_per_flux = u16(d + 44);
    for (uint32_t i = 0; i < 8; i++)
        f->date[i] = (char)d[20 + i];
    f->date[8] = 0;
    for (uint32_t i = 0; i < 16; i++)
        f->tag[i] = (char)d[28 + i];
    f->tag[16] = 0;
    f->n = n;
    return 1;
}

void msh_get(const struct msh_file *f, uint32_t i, struct msh_shower *s)
{
    const uint8_t *r = f->recs + i * MSH_REC;
    s->iau = u16(r);
    s->code[0] = (char)r[2];
    s->code[1] = (char)r[3];
    s->code[2] = (char)r[4];
    s->code[3] = 0;
    s->flags = r[5];
    s->peak = u16(r + 6) / 100.0;
    s->before = r[8] / 2.0;
    s->after = r[9] / 2.0;
    s->ra = u16(r + 10) / 100.0;
    s->dec = s16(r + 12) / 100.0;
    s->dra = s16(r + 14) / 1000.0;
    s->ddec = s16(r + 16) / 1000.0;
    s->a = u16(r + 18) / 1000.0;
    s->b = u16(r + 20) / 1000.0;
    s->c = u16(r + 22) / 100.0;
    s->lam0_off = s16(r + 24) / 100.0;
    s->flux = u16(r + 26) / 10000.0;
    s->vg = r[28];
    s->name = (const char *)f->pool + u16(r + 30);
}

static double wrap180(double d)
{
    return sky_norm(d + 180.0) - 180.0;
}

/* log of (e^(-a y/c) + e^(b y/c))^(-c), kept in logs (Report 13's eq. 11) */
static double gld4_log(const struct msh_shower *s, double y)
{
    const double u = -s->a * y / s->c, v = s->b * y / s->c, m = u > v ? u : v;
    return -s->c * (m + log(exp(u - m) + exp(v - m)));
}

double msh_activity(const struct msh_shower *s, double lam)
{
    const double x = wrap180(lam - s->peak);
    if ((s->flags & MSH_G) && s->c > 0.0) {
        const double y_pk = -s->lam0_off;
        const double y_mode = (s->a > 0.0 && s->b > 0.0) ? s->c / (s->a + s->b) * log(s->a / s->b) : y_pk;
        return exp(gld4_log(s, x + y_pk) - gld4_log(s, y_mode));
    }
    return x < 0.0 ? exp(s->a * x) : exp(-s->b * x);
}

double msh_zhr(const struct msh_shower *s, double lam, uint32_t k)
{
    if (!(s->flags & MSH_STRENGTH))
        return -1.0;
    return s->flux * (double)k * msh_activity(s, lam);
}

void msh_radiant_at(const struct msh_shower *s, double lam, double *ra, double *dec)
{
    const double days = wrap180(lam - s->peak) / SKY_DEG_PER_DAY;
    *ra = sky_norm(s->ra + s->dra * days);
    *dec = s->dec + s->ddec * days;
}

uint32_t msh_events(const struct msh_file *f, double t_from, double t_to, struct msh_event *out, uint32_t max)
{
    uint32_t n = 0;
    struct msh_shower s;
    for (uint32_t i = 0; i < f->n; i++) {
        msh_get(f, i, &s);
        double t = sky_time_of_longitude(s.peak, t_from);
        while (t > t_from)
            t -= 365.2422;
        while (t < t_to) {
            if (t >= t_from && n < max) {
                /* insertion into time order (a few hundred at most) */
                const int32_t m = sky_minutes_of_t(t);
                uint32_t j = n++;
                while (j > 0 && out[j - 1].utc_min > m) {
                    out[j] = out[j - 1];
                    j--;
                }
                out[j].utc_min = m;
                out[j].shower = (uint16_t)i;
            }
            t = sky_time_of_longitude(s.peak, t + 365.2422);
        }
    }
    return n;
}

uint32_t msh_nearest_future(const struct msh_event *e, uint32_t n, int32_t utc_min)
{
    for (uint32_t i = 0; i < n; i++)
        if (e[i].utc_min >= utc_min)
            return i;
    return n ? n - 1u : 0u;
}

void msh_outlook(const struct msh_shower *s, double t, double lat, double lon, uint32_t k, struct msh_outlook *o)
{
    const double lam = sky_solar_longitude(t);
    double ra, dec, saz;
    msh_radiant_at(s, lam, &ra, &dec);
    sky_radiant_altaz(ra, dec, t, lat, lon, &o->alt, &o->az);
    sky_sun_altaz(t, lat, lon, &o->sun_alt, &saz);
    o->dn = sky_day_night(o->sun_alt);
    o->zhr = msh_zhr(s, lam, k);
    o->rate = o->zhr < 0.0 ? -1.0 : o->zhr * (o->alt > 0.0 ? sin(o->alt * (3.14159265358979323846 / 180.0)) : 0.0);
}

void msh_best(const struct msh_shower *s, double t, double lat, double lon, uint32_t k, uint32_t step, struct msh_best *b)
{
    struct msh_outlook o;
    b->alt = -1000.0;
    b->minutes_up = 0;
    for (uint32_t i = 0; i < 24u * 60u; i += step) {
        const double tt = t - 0.5 + i / 1440.0;
        msh_outlook(s, tt, lat, lon, k, &o);
        if (o.alt > 0.0)
            b->minutes_up += step;
        if (o.alt > b->alt) {
            b->alt = o.alt;
            b->t = tt;
            b->rate = o.rate;
        }
    }
}
