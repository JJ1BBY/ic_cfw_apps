/* SPDX-License-Identifier: MIT */
/* The text of DETAIL and of the list rows: see aprs_detail.h. */
#include "aprs_detail.h"
#include "aprs_geo.h"

struct buf {
    char *p;
    uint32_t n, max;
};

static void put(struct buf *b, const char *s)
{
    while (*s && b->n < b->max)
        b->p[b->n++] = *s++;
    b->p[b->n] = 0;
}

static void putc_(struct buf *b, char c)
{
    if (b->n < b->max)
        b->p[b->n++] = c;
    b->p[b->n] = 0;
}

static void putu(struct buf *b, uint32_t v)
{
    char d[10];
    uint32_t n = 0;
    do {
        d[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    while (n)
        putc_(b, d[--n]);
}

static void puti(struct buf *b, int32_t v)
{
    if (v < 0) {
        putc_(b, '-');
        v = -v;
    }
    putu(b, (uint32_t)v);
}

static void put2(struct buf *b, uint32_t v)
{
    putc_(b, (char)('0' + v / 10u % 10u));
    putc_(b, (char)('0' + v % 10u));
}

int detail_reach(const struct tab_entry *e, int own_ok, const int32_t own[2], uint32_t *km, uint32_t *bearing,
                 int32_t *dx, int32_t *dy)
{
    if (!own_ok || !e->has_pos || aprs_geo_vec(own[0], own[1], e->lat_e5, e->lon_e5, dx, dy))
        return 0;
    *km = aprs_geo_km(*dx, *dy);
    *bearing = aprs_geo_bearing(*dx, *dy);
    return *km <= 9999u;
}

static const char *const mice_names[16] = {
    "M0 OFF DUTY", "M1 EN ROUTE", "M2 IN SERVICE", "M3 RETURNING", "M4 COMMITTED", "M5 SPECIAL", "M6 PRIORITY",
    "EMERGENCY", "C0 CUSTOM-0", "C1 CUSTOM-1", "C2 CUSTOM-2", "C3 CUSTOM-3", "C4 CUSTOM-4", "C5 CUSTOM-5",
    "C6 CUSTOM-6", "UNKNOWN MSG"};

uint32_t detail_row_text(const struct tab_entry *e, char *out, uint32_t cols)
{
    struct buf b = {out, 0, cols};
    out[0] = 0;
    const struct aprs_info *i = &e->info;
    if (i->kind == APRS_K_MESSAGE) {
        put(&b, i->msg_ack == 1 ? "ACK>" : i->msg_ack == 2 ? "REJ>" : ">");
        put(&b, i->name);
        putc_(&b, ' ');
        if (!i->msg_ack)
            put(&b, e->text);
        else
            put(&b, i->msg_id);
    } else if (i->has_wx) {
        /* weather: the temperature, humidity and wind, not the station's unit code */
        put(&b, "WX");
        if (i->wx_temp != APRS_UNKNOWN) {
            putc_(&b, ' ');
            puti(&b, (i->wx_temp - 32) * 5 / 9);
            putc_(&b, 'C');
        }
        if (i->wx_hum != APRS_UNKNOWN) {
            putc_(&b, ' ');
            puti(&b, i->wx_hum);
            putc_(&b, '%');
        }
        if (i->wx_wind != APRS_UNKNOWN) {
            put(&b, " W");
            puti(&b, i->wx_wind);
        }
    } else if (e->text_len) {
        const char *p = e->text;
        while (*p == ' ')
            p++;
        put(&b, p);
    } else if (i->kind == APRS_K_MICE) {
        put(&b, mice_names[i->mice_msg & 15u] + 3 * (i->mice_msg != 7 && i->mice_msg != 15));
    }
    return b.n;
}

/* wrap s into lines of DETAIL_COLS from line n; the new count */
static uint32_t wrap(char lines[DETAIL_MAX][DETAIL_COLS + 1], uint32_t n, const char *s, uint32_t len)
{
    for (uint32_t at = 0; at < len && n < DETAIL_MAX; n++) {
        uint32_t k = 0;
        while (k < DETAIL_COLS && at < len)
            lines[n][k++] = s[at++];
        lines[n][k] = 0;
    }
    return n;
}

uint32_t detail_build(const struct tab_entry *e, int own_ok, const int32_t own[2], char lines[DETAIL_MAX][DETAIL_COLS + 1])
{
    const struct aprs_info *i = &e->info;
    uint32_t n = 0;
    struct buf b;
#define LINE() (b.p = lines[n], b.n = 0, b.max = DETAIL_COLS, lines[n][0] = 0)
    /* 0: the name; objects and items with the station that sent them */
    LINE();
    put(&b, e->name);
    if (i->kind == APRS_K_OBJECT || i->kind == APRS_K_ITEM) {
        put(&b, i->kind == APRS_K_OBJECT ? " OBJECT" : " ITEM");
        if (i->killed)
            put(&b, " KILLED");
        put(&b, " BY ");
        put(&b, e->from);
    }
    n++;
    /* 1: when, how many */
    LINE();
    put(&b, "TIME ");
    put2(&b, e->hh);
    putc_(&b, ':');
    put2(&b, e->mm);
    putc_(&b, ':');
    put2(&b, e->ss);
    put(&b, "  HEARD ");
    putu(&b, e->heard);
    n++;
    /* 2: the position and its locator */
    LINE();
    put(&b, "POS ");
    if (e->has_pos) {
        char la[9], lo[10], g[7];
        tab_lat_text(e->lat_e5 * 100, la);
        tab_lon_text(e->lon_e5 * 100, lo);
        tab_grid(e->lat_e5 * 100, e->lon_e5 * 100, g);
        put(&b, la);
        putc_(&b, ' ');
        put(&b, lo);
        putc_(&b, ' ');
        put(&b, g);
        if (i->has_pos && i->ambiguity)
            putc_(&b, '~');
    } else {
        put(&b, "---");
    }
    n++;
    /* 3: from the station */
    LINE();
    put(&b, "DIST ");
    uint32_t km, brg;
    int32_t dx, dy;
    if (detail_reach(e, own_ok, own, &km, &brg, &dx, &dy)) {
        putu(&b, km);
        put(&b, " km  BRG ");
        putc_(&b, (char)('0' + brg / 100u));
        put2(&b, brg);
    } else {
        put(&b, !own_ok ? "--- (NO GPS)" : "---");
    }
    n++;
    /* 4: speed, course, altitude (the ones sent) */
    LINE();
    if (i->speed_kn != APRS_UNKNOWN) {
        put(&b, "SPD ");
        putu(&b, (uint32_t)((i->speed_kn * 1852 + 500) / 1000));
        put(&b, " km/h  ");
    }
    if (i->course != APRS_UNKNOWN) {
        put(&b, "CSE ");
        putc_(&b, (char)('0' + i->course / 100));
        put2(&b, (uint32_t)i->course);
    }
    if (b.n)
        n++;
    /* 5: altitude and range (their own line: with speed and course they need 36 columns) */
    LINE();
    if (i->alt_m != APRS_NO_ALT) {
        put(&b, "ALT ");
        puti(&b, i->alt_m);
        put(&b, " m");
    }
    if (i->range_km) {
        put(&b, b.n ? "  RNG " : "RNG ");
        putu(&b, (uint32_t)i->range_km);
        put(&b, " km");
    }
    if (b.n)
        n++;
    /* 5: what it was */
    LINE();
    switch (i->kind) {
    case APRS_K_POS: put(&b, i->has_wx ? "WEATHER" : "POSITION"); break;
    case APRS_K_MICE: put(&b, "MIC-E "); put(&b, mice_names[i->mice_msg & 15u]); break;
    case APRS_K_OBJECT: put(&b, "OBJECT"); break;
    case APRS_K_ITEM: put(&b, "ITEM"); break;
    case APRS_K_MESSAGE:
        put(&b, i->msg_ack == 1 ? "ACK " : i->msg_ack == 2 ? "REJ " : "MSG ");
        put(&b, e->to_me ? "TO YOU " : "TO ");
        if (!e->to_me)
            put(&b, i->name), putc_(&b, ' ');
        if (i->msg_id[0]) {
            putc_(&b, '{');
            put(&b, i->msg_id);
            putc_(&b, '}');
        }
        break;
    case APRS_K_STATUS: put(&b, "STATUS"); if (i->grid[0]) { putc_(&b, ' '); put(&b, i->grid); } break;
    case APRS_K_WX: put(&b, "WEATHER"); break;
    default: put(&b, "OTHER"); break;
    }
    if (i->compressed)
        put(&b, " COMP");
    if (i->sym_table) {
        put(&b, "  SYM ");
        putc_(&b, i->sym_table >= 0x21 && i->sym_table <= 0x7E ? i->sym_table : '?');
        putc_(&b, i->sym_code >= 0x21 && i->sym_code <= 0x7E ? i->sym_code : '?');
    }
    n++;
    /* 6, 7: weather */
    if (i->has_wx) {
        LINE();
        if (i->wx_dir != APRS_UNKNOWN || i->wx_wind != APRS_UNKNOWN) {
            put(&b, "WIND ");
            if (i->wx_dir != APRS_UNKNOWN)
                puti(&b, i->wx_dir);
            else
                put(&b, "---");
            putc_(&b, '/');
            if (i->wx_wind != APRS_UNKNOWN)
                puti(&b, i->wx_wind);
            put(&b, i->compressed ? " kn" : " mph");
        }
        if (i->wx_gust != APRS_UNKNOWN) {
            put(&b, " GUST ");
            puti(&b, i->wx_gust);
        }
        if (i->wx_rain1h != APRS_UNKNOWN) {
            put(&b, " RAIN ");
            puti(&b, i->wx_rain1h);
        }
        if (b.n)
            n++;
        LINE();
        if (i->wx_temp != APRS_UNKNOWN) {
            put(&b, "TEMP ");
            puti(&b, (i->wx_temp - 32) * 5 / 9);
            put(&b, " C  ");
        }
        if (i->wx_hum != APRS_UNKNOWN) {
            put(&b, "HUM ");
            puti(&b, i->wx_hum);
            put(&b, "%  ");
        }
        if (i->wx_press != APRS_UNKNOWN) {
            puti(&b, i->wx_press / 10);
            putc_(&b, '.');
            putc_(&b, (char)('0' + i->wx_press % 10));
            put(&b, " hPa");
        }
        if (b.n)
            n++;
    }
    /* the text, then the whole packet */
    if (e->text_len && n < DETAIL_MAX) {
        lines[n][0] = 0;
        n++;                                /* a blank line before it */
        n = wrap(lines, n, e->text, e->text_len);
    }
    if (n < DETAIL_MAX) {
        LINE();
        put(&b, "RAW");
        n++;
        n = wrap(lines, n, e->raw, e->raw_len);
    }
#undef LINE
    return n;
}
