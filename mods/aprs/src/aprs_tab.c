/* SPDX-License-Identifier: MIT */
/* The stations heard: see aprs_tab.h. No struct copies (the SD build has no memcpy). */
#include "aprs_tab.h"
#include "aprs_icon.h"
#include "aprs_big.h"
#ifdef APRS_BIG
char *tab_line;                               /* 600 bytes from the heap (aprs.c, before the first tab_add) */
#endif

void tab_init(struct tab *t)
{
    uint8_t *p = (uint8_t *)t;
    for (uint32_t i = 0; i < sizeof *t; i++)
        p[i] = 0;
}

uint32_t tab_ascii(const uint8_t *p, uint32_t n, char *out, uint32_t max)
{
    uint32_t k = 0;
    for (uint32_t i = 0; i < n && k < max; i++)
        out[k++] = p[i] >= 0x20 && p[i] <= 0x7E ? (char)p[i] : '?';
    out[k] = 0;
    return k;
}

static int same(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

static void copy(char *d, const char *s, uint32_t max)
{
    uint32_t i = 0;
    while (s[i] && i < max)
        d[i] = s[i], i++;
    d[i] = 0;
}

static void info_copy(struct aprs_info *d, const struct aprs_info *s)
{
    const uint8_t *a = (const uint8_t *)s;
    uint8_t *b = (uint8_t *)d;
    for (uint32_t i = 0; i < sizeof *d; i++)
        b[i] = a[i];
}

uint32_t tab_add(struct tab *t, const struct aprs_ax25 *x, const struct aprs_info *info, const char *mycall,
                 uint32_t hh, uint32_t mm, uint32_t ss)
{
    char src[10], name[10];
    aprs_call_text(&x->a[1], src);
    int obj = (info->kind == APRS_K_OBJECT || info->kind == APRS_K_ITEM) && info->name[0];
    copy(name, obj ? info->name : src, 9);
    /* the entry of this name, or a new one (the oldest when full) */
    uint32_t at = 0, slot;
    while (at < t->n && !same(t->e[t->order[at]].name, name))
        at++;
    if (at < t->n) {
        slot = t->order[at];
    } else if (t->n < TAB_MAX) {
        slot = t->n;
        at = t->n++;
        t->order[at] = (uint8_t)slot;
        uint8_t *p = (uint8_t *)&t->e[slot];
        for (uint32_t i = 0; i < sizeof t->e[slot]; i++)
            p[i] = 0;
    } else {
        at = TAB_MAX - 1u;
        slot = t->order[at];
        if (t->e[slot].unread && t->unread)
            t->unread--;
        uint8_t *p = (uint8_t *)&t->e[slot];
        for (uint32_t i = 0; i < sizeof t->e[slot]; i++)
            p[i] = 0;
    }
    for (; at > 0; at--)                    /* to the top */
        t->order[at] = t->order[at - 1u];
    t->order[0] = (uint8_t)slot;
    struct tab_entry *e = &t->e[slot];
    copy(e->name, name, 9);
    copy(e->from, obj ? src : "", 9);
    e->hh = (uint8_t)hh;
    e->mm = (uint8_t)mm;
    e->ss = (uint8_t)ss;
    e->heard++;
    info_copy(&e->info, info);
    if (info->has_pos) {
        e->lat_e5 = info->lat_e7 / 100;
        e->lon_e5 = info->lon_e7 / 100;
        e->has_pos = 1;
        /* the track: a new point when it moved TAB_TRACK_MIN or more from the last one */
        int32_t dla = 0, dlo = 0;
        if (e->track_n) {
            dla = e->lat_e5 - e->track[e->track_n - 1u][0];
            dlo = e->lon_e5 - e->track[e->track_n - 1u][1];
            if (dla < 0) dla = -dla;
            if (dlo < 0) dlo = -dlo;
        }
        if (!e->track_n || dla + dlo >= TAB_TRACK_MIN) {
            if (e->track_n == TAB_TRACK) {
                for (uint32_t k = 1; k < TAB_TRACK; k++) {
                    e->track[k - 1u][0] = e->track[k][0];
                    e->track[k - 1u][1] = e->track[k][1];
                }
                e->track_n--;
            }
            e->track[e->track_n][0] = e->lat_e5;
            e->track[e->track_n][1] = e->lon_e5;
            e->track_n++;
        } else {
            e->track[e->track_n - 1u][0] = e->lat_e5;     /* a small move: the last point follows */
            e->track[e->track_n - 1u][1] = e->lon_e5;
        }
    }
    if (info->sym_table) {
        e->sym_table = info->sym_table;
        e->sym_code = info->sym_code;
    } else if (!e->sym_table && !obj && aprs_icon_ssid(x->a[1].ssid)) {
        e->sym_table = '/';
        e->sym_code = aprs_icon_ssid(x->a[1].ssid);
    }
    e->text_len = (uint8_t)tab_ascii(x->info + info->text_at, info->text_len, e->text, TAB_TEXT);
    e->info.text_at = 0;
    e->info.text_len = e->text_len;
#ifdef APRS_BIG
    char *const line = tab_line;
    uint32_t n = aprs_tnc2(x, line, 600);
#else
    static char line[600];
    uint32_t n = aprs_tnc2(x, line, sizeof line);
#endif
    if (n > TAB_RAW) {
        n = TAB_RAW;
        line[n - 3] = line[n - 2] = line[n - 1] = '.';
    }
    e->raw_len = (uint16_t)tab_ascii((const uint8_t *)line, n, e->raw, TAB_RAW);
    /* a message to me: the addressee is mycall (with its SSID, or without when mycall has none) */
    int mine = info->kind == APRS_K_MESSAGE && !info->msg_ack && mycall && mycall[0] && same(info->name, mycall);
    if (mine && !e->unread) {
        e->unread = 1;
        t->unread++;
    }
    e->to_me = (uint8_t)mine;
    t->gen++;
    return slot;
}

void tab_read(struct tab *t, uint32_t slot)
{
    if (slot < TAB_MAX && t->e[slot].unread) {
        t->e[slot].unread = 0;
        if (t->unread)
            t->unread--;
        t->gen++;
    }
}

void tab_grid(int32_t lat_e7, int32_t lon_e7, char out[7])
{
    uint32_t lo = (uint32_t)(lon_e7 + 1800000000), la = (uint32_t)(lat_e7 + 900000000);
    if (lo >= 3600000000u)
        lo = 3599999999u;
    if (la >= 1800000000u)
        la = 1799999999u;
    out[0] = (char)('A' + lo / 200000000u);
    out[1] = (char)('A' + la / 100000000u);
    out[2] = (char)('0' + lo % 200000000u / 20000000u);
    out[3] = (char)('0' + la % 100000000u / 10000000u);
    out[4] = (char)('a' + lo % 20000000u * 12u / 10000000u);           /* 24 parts of 2 degrees */
    out[5] = (char)('a' + la % 10000000u * 24u / 10000000u);           /* 24 parts of 1 degree */
    out[6] = 0;
}

/* degrees and hundredths of minutes from 1e-7 degrees (rounded) */
static void dm(int32_t v, uint32_t *deg, uint32_t *hm)
{
    uint32_t a = (uint32_t)(v < 0 ? -v : v);
    uint32_t d = a / 10000000u, f = a % 10000000u;
    uint32_t h = (f * 3u + 2500u) / 5000u;                              /* 1/6000 degree = 5000/3 units */
    if (h >= 6000u) {
        h -= 6000u;
        d++;
    }
    *deg = d;
    *hm = h;
}

static char *digits(char *p, uint32_t v, uint32_t n)
{
    for (uint32_t i = n; i > 0; i--) {
        p[i - 1] = (char)('0' + v % 10u);
        v /= 10u;
    }
    return p + n;
}

void tab_lat_text(int32_t lat_e7, char out[9])
{
    uint32_t d, h;
    dm(lat_e7, &d, &h);
    char *p = digits(out, d, 2);
    p = digits(p, h / 100u, 2);
    *p++ = '.';
    p = digits(p, h % 100u, 2);
    *p++ = lat_e7 < 0 ? 'S' : 'N';
    *p = 0;
}

void tab_lon_text(int32_t lon_e7, char out[10])
{
    uint32_t d, h;
    dm(lon_e7, &d, &h);
    char *p = digits(out, d, 3);
    p = digits(p, h / 100u, 2);
    *p++ = '.';
    p = digits(p, h % 100u, 2);
    *p++ = lon_e7 < 0 ? 'W' : 'E';
    *p = 0;
}

uint32_t tab_log_line(const struct aprs_ax25 *x, uint32_t year, uint32_t month, uint32_t day,
                      uint32_t hh, uint32_t mm, uint32_t ss, char *out, uint32_t size)
{
    if (size < 24)
        return 0;
    char *p = digits(out, year, 4);
    *p++ = '-';
    p = digits(p, month, 2);
    *p++ = '-';
    p = digits(p, day, 2);
    *p++ = ' ';
    p = digits(p, hh, 2);
    *p++ = ':';
    p = digits(p, mm, 2);
    *p++ = ':';
    p = digits(p, ss, 2);
    *p++ = ' ';
    uint32_t n = (uint32_t)(p - out);
    n += aprs_tnc2(x, out + n, size - n - 2u);
    out[n++] = '\r';
    out[n++] = '\n';
    return n;
}
