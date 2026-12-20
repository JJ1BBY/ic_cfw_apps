/* SPDX-License-Identifier: MIT */
/* The APRS-IS client (aprs_is.h). */
#include "aprs_is.h"

#define SILENT 90000u
#define LOGRESP_WAIT 30000u
#define BACKOFF_FIRST 10000u
#define BACKOFF_MAX 600000u
#define GOOD_SESSION 300000u
#define FILTER_GAP 300000u

static void copy(char *d, const char *s, uint32_t max)
{
    uint32_t i = 0;
    while (s && s[i] && i + 1u < max) {
        d[i] = s[i];
        i++;
    }
    d[i] = 0;
}

static void put(struct aprs_is *s, const char *t, uint32_t n)
{
    for (uint32_t i = 0; i < n && s->n_out < APRS_IS_OUT; i++)
        s->out[s->n_out++] = t[i];
}

static void puts_(struct aprs_is *s, const char *t)
{
    uint32_t n = 0;
    while (t[n])
        n++;
    put(s, t, n);
}

/* "35.68" style: degrees with 2 decimals (about 1 km), from 1e-7 degrees */
static void deg(char *o, int32_t v)
{
    uint32_t k = 0;
    if (v < 0) {
        o[k++] = '-';
        v = -v;
    }
    const uint32_t c = ((uint32_t)v + 50000u) / 100000u;     /* hundredths */
    char d[8];
    uint32_t n = 0, w = c / 100u;
    do {
        d[n++] = (char)('0' + w % 10u);
        w /= 10u;
    } while (w);
    while (n)
        o[k++] = d[--n];
    o[k++] = '.';
    o[k++] = (char)('0' + c / 10u % 10u);
    o[k++] = (char)('0' + c % 10u);
    o[k] = 0;
}

static void num(char *o, uint32_t v)
{
    char d[12];
    uint32_t n = 0, k = 0;
    do {
        d[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    while (n)
        o[k++] = d[--n];
    o[k] = 0;
}

/* " filter r/LAT/LON/KM" into s->filter (empty without a position or a range) */
static void make_filter(struct aprs_is *s)
{
    s->filter[0] = 0;
    if (!s->range_km || !s->have_pos)
        return;
    char a[16], b[16], c[12];
    deg(a, s->lat_e7);
    deg(b, s->lon_e7);
    num(c, s->range_km);
    uint32_t k = 0;
    const char *parts[] = {"r/", a, "/", b, "/", c};
    for (uint32_t p = 0; p < 6u; p++)
        for (const char *q = parts[p]; *q && k + 1u < sizeof s->filter; q++)
            s->filter[k++] = *q;
    s->filter[k] = 0;
    s->flat_e7 = s->lat_e7;
    s->flon_e7 = s->lon_e7;
}

void aprs_is_init(struct aprs_is *s, const char *call, const char *pass, uint32_t range_km,
                  aprs_is_line_fn on_line, void *ctx)
{
    char *z = (char *)s;
    for (uint32_t i = 0; i < sizeof *s; i++)
        z[i] = 0;
    copy(s->call, call, sizeof s->call);
    for (uint32_t i = 0; s->call[i]; i++) {
        if (s->call[i] >= 'a' && s->call[i] <= 'z')
            s->call[i] = (char)(s->call[i] - 32);
        if (s->call[i] == '-' && s->call[i + 1] == '0' && s->call[i + 2] == 0)
            s->call[i] = 0;                   /* "-0" is never used */
    }
    /* the passcode: digits only (else -1, receive only) */
    uint32_t ok = pass && pass[0];
    for (uint32_t i = 0; ok && pass[i]; i++)
        ok = pass[i] >= '0' && pass[i] <= '9' && i < 6u;
    copy(s->pass, ok ? pass : "-1", sizeof s->pass);
    s->range_km = range_km;
    s->on_line = on_line;
    s->ctx = ctx;
    s->backoff = BACKOFF_FIRST;
    s->state = IS_OFF;
}

static void to(struct aprs_is *s, uint32_t state, uint32_t now)
{
    s->state = state;
    s->t_state = now;
}

static void ended(struct aprs_is *s, uint32_t why, uint32_t now)
{
    /* a session that lasted: start the back-off again from the shortest */
    if ((s->state == IS_VERIFIED || s->state == IS_RXONLY) && now - s->t_state >= GOOD_SESSION)
        s->backoff = BACKOFF_FIRST;
    s->why = why;
    s->t_retry = now + s->backoff;
    s->backoff = s->backoff * 2u > BACKOFF_MAX ? BACKOFF_MAX : s->backoff * 2u;
    s->n_in = 0;
    s->skip = 0;
    s->n_out = 0;
    to(s, IS_IDLE, now);
}

uint32_t aprs_is_tick(struct aprs_is *s, uint32_t now, uint32_t on, uint32_t net_ok)
{
    const int linked = s->state >= IS_CONNECTING;
    if (!on || !net_ok) {
        const uint32_t why = on ? IS_WHY_NET : IS_WHY_OFF;
        if (linked) {
            ended(s, why, now);
            s->t_retry = now;                 /* when it comes back: at once */
        }
        to(s, on ? IS_WAIT_NET : IS_OFF, now);
        return linked ? IS_DO_CLOSE : IS_DO_NOTHING;
    }
    switch (s->state) {
    case IS_OFF:
    case IS_WAIT_NET:
        s->t_retry = now;
        to(s, IS_IDLE, now);
        /* fall through */
    case IS_IDLE:
        if ((int32_t)(now - s->t_retry) >= 0) {
            s->connects++;
            to(s, IS_CONNECTING, now);
            return IS_DO_CONNECT;
        }
        break;
    case IS_CONNECTING:
        if (now - s->t_state >= LOGRESP_WAIT) {   /* the caller never said: given up */
            ended(s, IS_WHY_FAILED, now);
            return IS_DO_CLOSE;
        }
        break;
    case IS_LOGIN:
        if (now - s->t_state >= LOGRESP_WAIT) {
            ended(s, IS_WHY_NO_LOGRESP, now);
            return IS_DO_CLOSE;
        }
        /* fall through */
    case IS_VERIFIED:
    case IS_RXONLY:
        if (now - s->t_rx >= SILENT) {
            ended(s, IS_WHY_SILENT, now);
            return IS_DO_CLOSE;
        }
        /* the range filter again: moved a quarter of the radius, and not more often than FILTER_GAP */
        if (s->state != IS_LOGIN && s->range_km && s->have_pos && now - s->t_filter >= FILTER_GAP) {
            const int32_t dla = s->lat_e7 - s->flat_e7, dlo = s->lon_e7 - s->flon_e7;
            /* 1 km is about 90,000 x 1e-7 degree of latitude (less of longitude: a rough test) */
            const uint32_t q = s->range_km * 90000u / 4u;
            const uint32_t ala = (uint32_t)(dla < 0 ? -dla : dla), alo = (uint32_t)(dlo < 0 ? -dlo : dlo);
            if (ala >= q || alo >= q || !s->filter[0]) {
                make_filter(s);
                puts_(s, "#filter ");
                puts_(s, s->filter);
                puts_(s, "\r\n");
                s->filters++;
                s->t_filter = now;
            }
        }
        break;
    }
    return IS_DO_NOTHING;
}

void aprs_is_connected(struct aprs_is *s, uint32_t now)
{
    if (s->state != IS_CONNECTING)
        return;
    s->t_rx = now;
    s->n_out = 0;
    make_filter(s);
    puts_(s, "user ");
    puts_(s, s->call);
    puts_(s, " pass ");
    puts_(s, s->pass);
    puts_(s, " vers APRS705 0.1");
    if (s->filter[0]) {
        puts_(s, " filter ");
        puts_(s, s->filter);
        s->t_filter = now;
    }
    puts_(s, "\r\n");
    to(s, IS_LOGIN, now);
}

void aprs_is_failed(struct aprs_is *s, uint32_t now)
{
    if (s->state == IS_CONNECTING)
        ended(s, IS_WHY_FAILED, now);
}

void aprs_is_closed(struct aprs_is *s, uint32_t now)
{
    if (s->state >= IS_CONNECTING)
        ended(s, IS_WHY_CLOSED, now);
}

/* "# logresp CALL verified, server ..." -> 1 verified, 2 unverified, 0 not a logresp for us */
static uint32_t logresp(const struct aprs_is *s, const char *l, uint32_t n)
{
    static const char head[] = "# logresp ";
    uint32_t i = 0;
    for (; head[i]; i++)
        if (i >= n || l[i] != head[i])
            return 0;
    /* the call, case ignored */
    uint32_t k = 0;
    for (; s->call[k]; k++, i++) {
        if (i >= n)
            return 0;
        char c = l[i];
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 32);
        if (c != s->call[k])
            return 0;
    }
    if (i >= n || l[i] != ' ')
        return 0;
    i++;
    static const char v[] = "verified", u[] = "unverified";
    uint32_t j = 0;
    while (v[j] && i + j < n && l[i + j] == v[j])
        j++;
    if (!v[j])
        return 1;
    j = 0;
    while (u[j] && i + j < n && l[i + j] == u[j])
        j++;
    return u[j] ? 0u : 2u;
}

static void line(struct aprs_is *s, const char *l, uint32_t n, uint32_t now)
{
    s->t_rx = now;
    if (n && l[0] == '#') {
        s->comments++;
        if (s->state == IS_LOGIN) {
            const uint32_t r = logresp(s, l, n);
            if (r)
                to(s, r == 1u && s->pass[0] != '-' ? IS_VERIFIED : IS_RXONLY, now);
        }
        return;
    }
    if (!n)
        return;
    s->lines++;
    if (s->on_line && s->state >= IS_LOGIN)
        s->on_line(s->ctx, l, n);
}

void aprs_is_feed(struct aprs_is *s, const char *b, uint32_t n, uint32_t now)
{
    if (s->state < IS_LOGIN)
        return;
    for (uint32_t i = 0; i < n; i++) {
        const char c = b[i];
        if (c == '\n') {
            if (!s->skip) {
                uint32_t m = s->n_in;
                if (m && s->in[m - 1u] == '\r')
                    m--;
                line(s, s->in, m, now);
            }
            s->n_in = 0;
            s->skip = 0;
            continue;
        }
        if (s->skip)
            continue;
        if (c == 0) {                         /* no NUL in a line: the line is thrown away */
            s->bad_bytes++;
            s->skip = 1;
            continue;
        }
        if (s->n_in >= APRS_IS_LINE - 2u) {   /* longer than 512 with CR LF */
            s->too_long++;
            s->skip = 1;
            continue;
        }
        s->in[s->n_in++] = c;
    }
}

void aprs_is_position(struct aprs_is *s, int32_t lat_e7, int32_t lon_e7)
{
    s->lat_e7 = lat_e7;
    s->lon_e7 = lon_e7;
    s->have_pos = 1;
}

uint32_t aprs_is_send(struct aprs_is *s, const char *l, uint32_t n)
{
    if (s->state != IS_VERIFIED || n + 2u > APRS_IS_LINE || s->n_out + n + 2u > APRS_IS_OUT) {
        s->refused++;
        return 0;
    }
    put(s, l, n);
    put(s, "\r\n", 2);
    s->sent++;
    return 1;
}

uint32_t aprs_is_take(struct aprs_is *s, char *buf, uint32_t max)
{
    uint32_t n = s->n_out < max ? s->n_out : max;
    for (uint32_t i = 0; i < n; i++)
        buf[i] = s->out[i];
    for (uint32_t i = n; i < s->n_out; i++)
        s->out[i - n] = s->out[i];
    s->n_out -= n;
    return n;
}
