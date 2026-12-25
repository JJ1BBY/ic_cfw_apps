/* SPDX-License-Identifier: MIT */
/* ACARS RX List and DETAIL, drawn with the SDK's shapes and its 5 x 7 letters
 * (their widths are exact: 12 pixels a character at twice the size, 6 at
 * once). Colours Places: ui.h. */
#include "ic705.h"
#include "ic705_ui.h"
#include "ui.h"
#include "ac_db.h"
#include "ac_geo.h"
#include "ac_reg.h"

enum { D_FRAME = 1u, D_ROW0 = 2u, D_BOTTOM = 2u << AC_ROWS, D_SCOPE = 4u << AC_ROWS, D_ALL = (8u << AC_ROWS) - 1u };

static uint32_t ok, shown, dirty, epoch;
static uint32_t seen_gen, seen_top, seen_range, seen_freq, seen_page = 0xFFu, seen_n, seen_dtop, seen_db;
static int32_t seen_sel = -2, seen_own[2];
static uint32_t seen_own_ok = 2u, seen_pic;
static const struct ac_table *seen_t = (const struct ac_table *)1;
volatile uint32_t acars_draws;              /* parts drawn (the tests read it) */

void ui_open(void)
{
    ok = (uint32_t)ic_overlay_open(0, IC_SCREEN_H);
    ic_log_u32("acars.colours", ok ? (uint32_t)ic_gfx_colors() : 0u);
}

/* the registration without the dots that fill the 7-character address field in front
 * (".JA801A", "..B-KKO": the owner's recordings and photos) */
static const char *reg(const char *a)
{
    while (*a == '.')
        a++;
    return a;
}

static void two(char *o, uint32_t v)
{
    o[0] = (char)('0' + v / 10u % 10u);
    o[1] = (char)('0' + v % 10u);
}

/* v in decimal, no leading zeros; the length */
static uint32_t num(char *o, uint32_t v)
{
    char d[10];
    uint32_t n = 0, k = 0;
    do {
        d[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    while (n)
        o[k++] = d[--n];
    o[k] = 0;
    return k;
}

static void frame(void)
{
    ic_gfx_fill(0, UI_TOP, IC_SCREEN_W, UI_H, IC_COL_BG);
    ic_gfx_fill(0, UI_TOP, IC_SCREEN_W, 1, IC_COL_FRAME);
    ic_gfx_fill(121, UI_TOP + 1u, 1, UI_H - 1u, IC_COL_FRAME);
    /* the list's heading */
    ic_gfx_text(UI_AIRCRAFT_X, UI_HEAD_Y, "AIRCRAFT", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(UI_FLIGHT_X, UI_HEAD_Y, "FLIGHT", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(UI_TIME_X, UI_HEAD_Y, "TIME", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(UI_KM_X + 48u - 11u, UI_HEAD_Y, "km", 1, IC_COL_TEXT_SUB);
}

/* from the station to an aircraft: 1 and east / north in 100 m, the kilometres */
static int reach(const struct ui_state *s, const struct ac_entry *e, int32_t *dx, int32_t *dy, uint32_t *km)
{
    if (!s->own_ok || !e->has_pos || ac_geo_vec(s->own[0], s->own[1], e->lat, e->lon, dx, dy))
        return 0;
    *km = ac_geo_km(*dx, *dy);
    return 1;
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* the radar scope: north up, the station in the middle, the aircraft with a
 * position inside the range as points; the flight beside the chosen one and
 * the UI_LABELS newest; an arrow for the way each one moves (known from two
 * of its positions) */
static void scope(const struct ui_state *s)
{
    const struct ac_table *t = s->t;
    ic_gfx_fill(0, UI_TOP + 1u, 121, UI_H - 1u, IC_COL_BG);
    ic_gfx_circle(UI_SCOPE_CX, UI_SCOPE_CY, UI_SCOPE_R, IC_COL_METER_SCALE, 0);
    ic_gfx_circle(UI_SCOPE_CX, UI_SCOPE_CY, UI_SCOPE_R / 2, IC_COL_FRAME, 0);
    ic_gfx_text(57, 154, "N", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(57, 262, "S", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(1, 208, "W", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(113, 208, "E", 1, IC_COL_TEXT_SUB);
    char r[8];
    uint32_t k = 0, v = s->range_km;
    if (v >= 100u)
        r[k++] = (char)('0' + v / 100u % 10u);
    two(r + k, v);
    k += 2;
    r[k++] = 'k';
    r[k++] = 'm';
    r[k] = 0;
    ic_gfx_text(1, UI_HEAD_Y, r, 1, IC_COL_TEXT);
    /* top right: the aircraft drawn / all in the list */
    uint32_t on = 0;
    for (uint32_t i = 0; t && i < t->n; i++) {
        int32_t dx, dy;
        uint32_t km;
        if (reach(s, &t->e[t->order[i]], &dx, &dy, &km) && km <= s->range_km)
            on++;
    }
    char c[8];
    uint32_t cn = num(c, on);
    c[cn++] = '/';
    num(c + cn, t ? t->n : 0u);
    const int cw = (int)ic_gfx_text_width(c, 1);
    ic_gfx_text((uint32_t)(120 - cw), UI_HEAD_Y, c, 1, IC_COL_TEXT);
    if (!s->own_ok) {
        ic_gfx_text(UI_SCOPE_CX - 17, UI_SCOPE_CY - 3, "NO GPS", 1, IC_COL_WARN);
        return;
    }
    ic_gfx_fill(UI_SCOPE_CX - 1, UI_SCOPE_CY - 1, 3, 3, IC_COL_TEXT);
    if (!t)
        return;
    const int32_t span = (int32_t)s->range_km * 10;             /* the range in 100 m */
    /* 0: the arrows of the way they move; 1: the points over them; 2: the chosen one's
     * flight; 3: the flights of the UI_LABELS newest. A flight that would lie
     * on one already written goes to the left of its point, or is left out. */
    struct { int x, y, w; } box[UI_LABELS + 7u] = {         /* the letters already there: N S W E and the range */
        { 57, 154, 5 }, { 57, 262, 5 }, { 1, 208, 5 }, { 113, 208, 5 }, { 1, (int)UI_HEAD_Y, 29 },
        { 120 - cw, (int)UI_HEAD_Y, cw } };
    uint32_t boxes = 6, labels = 0;
    for (uint32_t pass = 0; pass < 4; pass++)
        for (uint32_t i = 0; i < t->n; i++) {
            const uint32_t slot = t->order[i];
            const struct ac_entry *e = &t->e[slot];
            const int sel = (int32_t)slot == s->sel;
            int32_t dx, dy;
            uint32_t km;
            if ((pass == 2 && !sel) || (pass == 3 && sel))
                continue;
            if (!reach(s, e, &dx, &dy, &km) || km > s->range_km)
                continue;                                       /* no position, or outside the range: not drawn */
            const int x = UI_SCOPE_CX + dx * UI_SCOPE_R / span, y = UI_SCOPE_CY - dy * UI_SCOPE_R / span;
            if (pass == 0) {
                /* the way it moves: an arrow from its point (the chosen one longer, in its colour) */
                if (e->heading != AC_NO_HEADING) {
                    const uint32_t h = e->heading;
                    const int len = sel ? 14 : 10;
                    const uint32_t ink = sel ? IC_COL_SELECT : IC_COL_TEXT_SUB;
                    const int tx = clampi(x + (len * ac_geo_sin(h) >> 14), 0, 119);
                    const int ty = clampi(y - (len * ac_geo_cos(h) >> 14), (int)UI_TOP + 1, 271);
                    ic_gfx_line(x, y, tx, ty, ink);
                    ic_gfx_tri(tx, ty,
                               clampi(tx - (5 * ac_geo_sin(h + 330u) >> 14), 0, 119),
                               clampi(ty + (5 * ac_geo_cos(h + 330u) >> 14), (int)UI_TOP + 1, 271),
                               clampi(tx - (5 * ac_geo_sin(h + 30u) >> 14), 0, 119),
                               clampi(ty + (5 * ac_geo_cos(h + 30u) >> 14), (int)UI_TOP + 1, 271), ink);
                }
                continue;
            }
            if (pass == 1) {
                ic_gfx_fill((uint32_t)(x - 1), (uint32_t)(y - 1), 3, 3, sel ? IC_COL_SELECT : IC_COL_TEXT);
                continue;
            }
            if (pass == 3 && labels++ >= UI_LABELS)
                continue;
            const char *name = e->flight[0] ? e->flight : reg(e->addr);
            const int w = (int)ic_gfx_text_width(name, 1), ly = clampi(y - 3, (int)UI_TOP + 2, 264);
            int lx = x + 4, placed = 0;
            for (int side = 0; side < 2 && !placed; side++, lx = x - 3 - w) {
                if (lx < 0 || lx + w > 119)
                    continue;
                placed = 1;
                for (uint32_t k = 0; k < boxes; k++)
                    if (lx < box[k].x + box[k].w + 2 && box[k].x < lx + w + 2 && ly < box[k].y + 9 && box[k].y < ly + 9)
                        placed = 0;
                if (placed)
                    break;
            }
            if (!placed)
                continue;
            box[boxes].x = lx;
            box[boxes].y = ly;
            box[boxes++].w = w;
            ic_gfx_text((uint32_t)lx, (uint32_t)ly, name, 1, sel ? IC_COL_SELECT : IC_COL_TEXT_SUB);
        }
}

/* a flag: 16 x 11 in a line of 1, runs of one colour as fills (as FT8 draws its flags) */
static void flag(uint32_t x, uint32_t y, const uint8_t *pic, const uint32_t *pal)
{
    ic_gfx_fill(x - 1u, y - 1u, AC_FLAG_W + 2u, AC_FLAG_H + 2u, IC_COL_FRAME);
    for (uint32_t r = 0; r < AC_FLAG_H; r++) {
        uint32_t start = 0, c0 = pic[r * 8u] & 15u;
        for (uint32_t i = 1; i <= AC_FLAG_W; i++) {
            uint32_t c = i < AC_FLAG_W ? (pic[r * 8u + i / 2u] >> (i % 2u * 4u)) & 15u : 16u;
            if (c != c0) {
                ic_gfx_fill(x + start, y + r, i - start, 1, pal[c0]);
                start = i;
                c0 = c;
            }
        }
    }
}

static void row(const struct ui_state *s, uint32_t i)
{
    const uint32_t y = UI_ROW_Y + UI_ROW_H * i;
    const struct ac_table *t = s->t;
    if (!t) {
        ic_gfx_fill(UI_LIST_X, y, IC_SCREEN_W - UI_LIST_X, UI_ROW_H, IC_COL_BG);
        if (i == 0)
            ic_gfx_text(UI_AIRCRAFT_X, y + 1u, "NO MEMORY", 2, IC_COL_WARN);
        return;
    }
    const uint32_t at = s->top + i;
    if (at >= t->n) {
        ic_gfx_fill(UI_LIST_X, y, IC_SCREEN_W - UI_LIST_X, UI_ROW_H, IC_COL_BG);
    } else {
        const uint32_t slot = t->order[at];
        const struct ac_entry *e = &t->e[slot];
        const int sel = (int32_t)slot == s->sel;
        const uint32_t ink = sel ? IC_COL_TEXT_ON_LIGHT : e->bad ? IC_COL_WARN : IC_COL_TEXT;
        ic_gfx_fill(UI_LIST_X, y, UI_SCROLL_X - 2u - UI_LIST_X, UI_ROW_H, sel ? IC_COL_SELECT : IC_COL_BG);
        ic_gfx_text(UI_AIRCRAFT_X, y + 1u, reg(e->addr), 2, ink);
        ic_gfx_text(UI_FLIGHT_X, y + 1u, e->flight, 2, ink);
        char tm[6];
        two(tm, e->hh);
        tm[2] = ':';
        two(tm + 3, e->mm);
        tm[5] = 0;
        ic_gfx_text(UI_TIME_X, y + 1u, tm, 2, ink);
        if (s->pal && (s->pic_ok >> slot & 1u))
            flag(UI_FLAG_X, y + 3u, s->pics + slot * AC_FLAG_BYTES, s->pal);
        /* the distance and an arrow toward the aircraft; without a position (its
         * or the station's), or past 9999 km: ---- and no arrow */
        int32_t dx, dy;
        uint32_t km;
        if (reach(s, e, &dx, &dy, &km) && km <= 9999u) {
            char d[5] = "    ";
            uint32_t p = 4;
            do {
                d[--p] = (char)('0' + km % 10u);
                km /= 10u;
            } while (km);
            ic_gfx_text(UI_KM_X, y + 1u, d, 2, ink);
            if (dx || dy) {
                const uint32_t b = ac_geo_bearing(dx, dy);
                const int32_t sn = ac_geo_sin(b), cs = ac_geo_cos(b);
                const int cx = (int)UI_BEARING_X + 8, cy = (int)y + 8;
                /* a shaft through the middle and a head at its far end */
                const int tx = cx + (7 * sn >> 14), ty = cy - (7 * cs >> 14);
                ic_gfx_line(cx - (7 * sn >> 14), cy + (7 * cs >> 14), tx, ty, ink);
                ic_gfx_tri(tx, ty, cx + (1 * sn >> 14) + (4 * cs >> 14), cy - (1 * cs >> 14) + (4 * sn >> 14),
                           cx + (1 * sn >> 14) - (4 * cs >> 14), cy - (1 * cs >> 14) - (4 * sn >> 14), ink);
            }
        } else {
            ic_gfx_text(UI_KM_X, y + 1u, "----", 2, sel ? IC_COL_TEXT_ON_LIGHT : IC_COL_TEXT_SUB);
        }
    }
    /* the scroll mark: this row's part of it */
    ic_gfx_fill(UI_SCROLL_X, y, 6, UI_ROW_H, IC_COL_BG);
    if (t->n > AC_ROWS) {
        const uint32_t all = UI_ROW_H * AC_ROWS;
        uint32_t a = UI_ROW_Y + all * s->top / t->n, b = UI_ROW_Y + all * (s->top + AC_ROWS) / t->n;
        uint32_t y0 = a > y ? a : y, y1 = b < y + UI_ROW_H ? b : y + UI_ROW_H;
        if (y1 > y0)
            ic_gfx_fill(UI_SCROLL_X, y0, 6, y1 - y0, IC_COL_SCROLL);
    }
}

static void arrow(uint32_t x, int up, int on)
{
    const uint32_t ink = on ? IC_COL_TEXT : IC_COL_TEXT_OFF;
    const int cx = (int)(x + UI_ARROW_W / 2u), cy = (int)(UI_BOT_Y + UI_BOT_H / 2u);
    ic_ui_button(x, UI_BOT_Y, UI_ARROW_W, UI_BOT_H, IC_BTN_DARK, on ? IC_STATE_NORMAL : IC_STATE_OFF, 0, 0);
    if (up)
        ic_gfx_tri(cx - 6, cy + 4, cx + 6, cy + 4, cx, cy - 5, ink);
    else
        ic_gfx_tri(cx - 6, cy - 4, cx + 6, cy - 4, cx, cy + 5, ink);
}

static void bottom(const struct ui_state *s)
{
    const struct ac_table *t = s->t;
    const uint32_t n = t ? t->n : 0u;
    ic_gfx_fill(UI_LIST_X, UI_ROW_Y + UI_ROW_H * AC_ROWS, IC_SCREEN_W - UI_LIST_X, UI_TOP + UI_H - (UI_ROW_Y + UI_ROW_H * AC_ROWS), IC_COL_BG);
    ic_ui_button(UI_DETAIL_X, UI_BOT_Y, UI_DETAIL_W, UI_BOT_H, IC_BTN_DARK, s->sel >= 0 ? IC_STATE_NORMAL : IC_STATE_OFF, 0, 0);
    ic_gfx_text(UI_DETAIL_X + 9u, UI_BOT_Y + 5u, "DETAIL", 2, s->sel >= 0 ? IC_COL_TEXT : IC_COL_TEXT_OFF);
    /* the channel (the radio's frequency) and when the last message came */
    char b[17];
    const uint32_t khz = s->freq_hz / 1000u;
    b[0] = khz >= 100000u ? (char)('0' + khz / 100000u % 10u) : ' ';
    two(b + 1, khz / 1000u);
    b[3] = '.';
    b[4] = (char)('0' + khz / 100u % 10u);
    two(b + 5, khz);
    b[7] = 0;
    ic_gfx_text(UI_INFO_X, UI_BOT_Y + 5u, b, 2, IC_COL_TEXT);
    if (n) {
        const struct ac_entry *e = &t->e[t->order[0]];
        two(b, e->hh);
        b[2] = ':';
        two(b + 3, e->mm);
        b[5] = ':';
        two(b + 6, e->ss);
        b[8] = 0;
        ic_gfx_text(UI_INFO_X + 8u * 12u, UI_BOT_Y + 5u, b, 2, IC_COL_TEXT_SUB);
    }
    arrow(UI_UP_X, 1, s->top > 0);
    arrow(UI_DOWN_X, 0, s->top + AC_ROWS < n);
}

/* DETAIL's title bar: a small button with a triangle */
static void step_button(uint32_t x, int up, int on)
{
    const uint32_t ink = on ? IC_COL_TEXT : IC_COL_TEXT_OFF;
    const int cx = (int)(x + UI_STEP_W / 2u), cy = 12;
    ic_ui_button(x, 1, UI_STEP_W, 21, IC_BTN_DARK, on ? IC_STATE_NORMAL : IC_STATE_OFF, 0, 0);
    if (up)
        ic_gfx_tri(cx - 6, cy + 4, cx + 6, cy + 4, cx, cy - 5, ink);
    else
        ic_gfx_tri(cx - 6, cy - 4, cx + 6, cy - 4, cx, cy + 5, ink);
}

/* "NAME value": the value cut to what is left of the 34 columns */
static uint32_t field(uint32_t x, uint32_t y, const char *name, const char *v)
{
    char b[UI_DETAIL_COLS + 1u];
    x = ic_gfx_text(x, y, name, 2, IC_COL_TEXT_SUB);
    uint32_t room = x < 4u + UI_DETAIL_COLS * 12u ? (4u + UI_DETAIL_COLS * 12u - x) / 12u : 0u, n = 0;
    while (v[n] && n < room)
        b[n] = v[n], n++;
    b[n] = 0;
    return ic_gfx_text(x, y, b, 2, IC_COL_TEXT);
}

/* "NAME a/b" of two fields (an empty one as "-"): when they do not fit, a is cut, so that b is seen */
static void two_fields(uint32_t y, const char *name, const uint8_t *rec, uint32_t f1, uint32_t f2)
{
    char a[AC_DB_LONGEST + 1u], c[AC_DB_LONGEST + 1u], out[UI_DETAIL_COLS + 1u], *p = out;
    const uint32_t room = UI_DETAIL_COLS - (ic_gfx_text_width(name, 2) / 12u);
    ac_db_field(rec, f1, a);
    ac_db_field(rec, f2, c);
    const char *pa = a[0] ? a : "-", *pc = c[0] ? c : "-";
    uint32_t la = 0, lc = 0;
    while (pa[la])
        la++;
    while (pc[lc])
        lc++;
    if (lc > room - 2u)
        lc = room - 2u;
    if (la + 1u + lc > room)
        la = room - 1u - lc;
    for (uint32_t i = 0; i < la; i++)
        *p++ = pa[i];
    *p++ = '/';
    for (uint32_t i = 0; i < lc; i++)
        *p++ = pc[i];
    *p = 0;
    field(4, y, name, out);
}

/* the aircraft data below the text (OpenSky's database, ACDB.BIN on the card) */
static void db_block(const struct ui_state *s)
{
    char a[AC_DB_LONGEST + 1u];
    const uint32_t y = UI_DB_Y;
    if (!s->db_file) {
        ic_gfx_text(4, y, "NO AIRCRAFT DATA (ACDB.BIN)", 2, IC_COL_TEXT_SUB);
        return;
    }
    if (!s->db_rec) {
        ic_gfx_text(4, y, s->db_state == AC_DB_NOT_FOUND ? "NOT IN THE AIRCRAFT DATA" : "-", 2, IC_COL_TEXT_SUB);
        return;
    }
    const uint8_t *r = s->db_rec;
    ac_db_field(r, AC_DB_TYPE, a);
    uint32_t x = field(4, y, "TYPECODE ", a[0] ? a : "-");
    ac_db_field(r, AC_DB_MODEL, a);
    field(x, y, " MODEL ", a[0] ? a : "-");
    two_fields(y + 16u, "MANUFACTURER ", r, AC_DB_MAKER, AC_DB_MAKER_ICAO);
    ac_db_field(r, AC_DB_CLASS, a);
    x = field(4, y + 32u, "CLASS ", a[0] ? a : "-");
    ac_db_field(r, AC_DB_ENGINES, a);
    field(x, y + 32u, " ENGINES ", a[0] ? a : "-");
    two_fields(y + 48u, "SERIAL/LINE ", r, AC_DB_SERIAL, AC_DB_LINE);
    two_fields(y + 64u, "BUILT/FIRST ", r, AC_DB_BUILT, AC_DB_FIRST_FLIGHT);
    /* the country: the flag of its registration first (REG.BIN), as in the list */
    ac_db_field(r, AC_DB_COUNTRY, a);
    x = ic_gfx_text(4, y + 80u, "COUNTRY ", 2, IC_COL_TEXT_SUB);
    if (s->pal && s->sel >= 0 && (s->pic_ok >> s->sel & 1u)) {
        flag(x + 1u, y + 83u, s->pics + (uint32_t)s->sel * AC_FLAG_BYTES, s->pal);
        x += AC_FLAG_W + 8u;
    }
    field(x, y + 80u, "", a[0] ? a : "-");
    ac_db_field(r, AC_DB_CALLSIGN, a);
    field(4, y + 96u, "OPERATOR ", a[0] ? a : "-");
}

static void detail(const struct ui_state *s)
{
    char b[UI_DETAIL_COLS + 1u];
    ic_ui_panel();
    ic_gfx_fill(0, 0, IC_SCREEN_W, 24, IC_COL_TITLE_BG);
    ic_gfx_fill(0, 23, IC_SCREEN_W, 1, IC_COL_FRAME);
    ic_gfx_text(205, 5, "DETAIL", 2, IC_COL_TEXT);
    if (!s->t || s->sel < 0)
        ic_ui_side_buttons(0, 0, 1);
    if (s->t && s->sel >= 0) {
        const struct ac_entry *e = &s->t->e[s->sel];
        /* top right: where this aircraft is in the list, and the previous / next one */
        uint32_t at = 0;
        while (at < s->t->n && s->t->order[at] != (uint32_t)s->sel)
            at++;
        uint32_t k = num(b, at + 1u);
        b[k++] = '/';
        num(b + k, s->t->n);
        ic_gfx_text(UI_STEP_X - 6u - ic_gfx_text_width(b, 2), 5, b, 2, IC_COL_TEXT_SUB);
        step_button(UI_STEP_X, 1, at > 0);
        step_button(UI_STEP_X + UI_STEP_W + 2u, 0, at + 1u < s->t->n);
        uint32_t x = ic_gfx_text(4, 30, "AIRCRAFT ", 2, IC_COL_TEXT_SUB);
        x = ic_gfx_text(x, 30, reg(e->addr), 2, IC_COL_TEXT);
        x = ic_gfx_text(x, 30, " FLIGHT ", 2, IC_COL_TEXT_SUB);
        ic_gfx_text(x, 30, e->flight, 2, IC_COL_TEXT);
        x = ic_gfx_text(4, 48, "TIME ", 2, IC_COL_TEXT_SUB);
        two(b, e->hh);
        b[2] = ':';
        two(b + 3, e->mm);
        b[5] = ':';
        two(b + 6, e->ss);
        b[8] = 0;
        x = ic_gfx_text(x, 48, b, 2, IC_COL_TEXT);
        x = ic_gfx_text(x, 48, " LABEL ", 2, IC_COL_TEXT_SUB);
        x = ic_gfx_text(x, 48, e->label, 2, IC_COL_TEXT);
        x = ic_gfx_text(x, 48, " BLOCK ", 2, IC_COL_TEXT_SUB);
        b[0] = e->block;
        b[1] = 0;
        ic_gfx_text(x, 48, b, 2, IC_COL_TEXT);
        ic_gfx_fill(4, 65, 408, 1, IC_COL_FRAME);
        uint32_t lines = 0;
        while (lines < 16u && ac_text_line(e, UI_DETAIL_COLS, lines, b))
            lines++;
        acars_detail_lines = lines;
        const uint32_t top = s->detail_top < lines ? s->detail_top : 0u;
        for (uint32_t l = 0; l < UI_DETAIL_TEXT && ac_text_line(e, UI_DETAIL_COLS, top + l, b); l++)
            ic_gfx_text(4, 68u + 16u * l, b, 2, e->bad ? IC_COL_WARN : IC_COL_TEXT);
        ic_ui_side_buttons(top > 0 ? 1 : 0, top + UI_DETAIL_TEXT < lines ? 1 : 0, 1);
        ic_gfx_fill(4, UI_DB_Y - 4u, 408, 1, IC_COL_FRAME);
        db_block(s);
    }
    ic_overlay_window(0, IC_SCREEN_H);
    ic_overlay_show(1);
    shown = 1;
}

/* "TUNE 131.450 MHz AM?" over the radio's screen (dimmed) */
static void ask(const struct ui_state *s)
{
    char b[24], *p = b;
    const uint32_t khz = s->tune_hz / 1000u;
    for (const char *t = "TUNE "; *t; )
        *p++ = *t++;
    if (khz >= 100000u)
        *p++ = (char)('0' + khz / 100000u % 10u);
    if (khz >= 10000u)
        *p++ = (char)('0' + khz / 10000u % 10u);
    *p++ = (char)('0' + khz / 1000u % 10u);
    *p++ = '.';
    *p++ = (char)('0' + khz / 100u % 10u);
    two(p, khz);
    p += 2;
    for (const char *t = " MHz AM?"; *t; )
        *p++ = *t++;
    *p = 0;
    ic_overlay_window(0, IC_SCREEN_H);
    ic_overlay_clear();
    ic_ui_dialog(b, "YES", "NO", -1);
    ic_overlay_show(1);
    shown = 1;
}

void ui_draw(const struct ui_state *s, int running)
{
    if (!ok || ic_launcher_open())
        return;
    if (ic_launcher_epoch() != epoch) {     /* the launcher's list was over us */
        epoch = ic_launcher_epoch();
        dirty = D_ALL;
        seen_page = 0xFFu;
    }
    if (!running || (s->hidden && !s->page)) {
        if (shown) {
            ic_overlay_show(0);
            shown = 0;
        }
        dirty = D_ALL;
        seen_page = 0xFFu;
        return;
    }
    const uint32_t gen = s->t ? s->t->gen : 0u, n = s->t ? s->t->n : 0u;
    if (s->page == 2u) {
        if (seen_page != 2u) {
            seen_page = 2u;
            ask(s);
            acars_draws++;
        }
        dirty = D_ALL;
        return;
    }
    if (s->page) {
        if (seen_page != 1u || gen != seen_gen || s->sel != seen_sel || s->detail_top != seen_dtop
            || s->db_state != seen_db || s->pic_ok != seen_pic) {
            seen_pic = s->pic_ok;
            seen_dtop = s->detail_top;
            seen_db = s->db_state;
            seen_page = 1u;
            seen_gen = gen;
            seen_sel = s->sel;
            detail(s);
            acars_draws++;
        }
        dirty = D_ALL;                      /* the list again after the page */
        return;
    }
    if (seen_page != 0u) {
        seen_page = 0u;
        dirty = D_ALL;
        if (shown) {                        /* from the page: not seen while it is redrawn */
            ic_overlay_show(0);
            shown = 0;
        }
    }
    const int moved = s->own_ok != seen_own_ok || s->own[0] != seen_own[0] || s->own[1] != seen_own[1];
    if (s->t != seen_t)
        dirty |= D_ALL;
    if (s->range_km != seen_range)
        dirty |= D_SCOPE;
    if (gen != seen_gen || s->top != seen_top || s->sel != seen_sel || n != seen_n || moved || s->pic_ok != seen_pic)
        dirty |= (D_BOTTOM - D_ROW0) | D_BOTTOM | D_SCOPE;
    seen_own_ok = s->own_ok;
    seen_own[0] = s->own[0];
    seen_own[1] = s->own[1];
    seen_pic = s->pic_ok;
    if (s->freq_hz != seen_freq)
        dirty |= D_BOTTOM;
    seen_t = s->t;
    seen_range = s->range_km;
    seen_gen = gen;
    seen_top = s->top;
    seen_sel = s->sel;
    seen_n = n;
    seen_freq = s->freq_hz;
    if (!dirty) {
        if (!shown) {
            ic_overlay_window(UI_TOP, UI_H);
            ic_overlay_show(1);
            shown = 1;
        }
        return;
    }
    /* one part a call: the frame (it clears everything) first */
    if (dirty & D_FRAME) {
        frame();
        dirty = D_ALL & ~D_FRAME;
    } else if (dirty & D_SCOPE) {
        scope(s);
        dirty &= ~D_SCOPE;
    } else if (dirty & D_BOTTOM) {
        bottom(s);
        dirty &= ~D_BOTTOM;
    } else {
        for (uint32_t i = 0; i < AC_ROWS; i++)
            if (dirty & (D_ROW0 << i)) {
                row(s, i);
                dirty &= ~(D_ROW0 << i);
                break;
            }
    }
    acars_draws++;
}

int ui_hit(uint32_t x, uint32_t y, uint32_t *row_out)
{
    if (y < UI_TOP)
        return UI_HIT_NONE;
    if (x < 120u)
        return UI_HIT_SCOPE;
    if (x >= UI_LIST_X && y >= UI_ROW_Y && y < UI_ROW_Y + UI_ROW_H * AC_ROWS && x < UI_SCROLL_X - 2u) {
        *row_out = (y - UI_ROW_Y) / UI_ROW_H;
        return UI_HIT_ROW;
    }
    if (y >= UI_BOT_Y - 2u) {
        if (x >= UI_DETAIL_X && x < UI_DETAIL_X + UI_DETAIL_W)
            return UI_HIT_DETAIL;
        if (x >= UI_INFO_X - 4u && x < UI_INFO_X + 7u * 12u + 4u)
            return UI_HIT_FREQ;
        if (x >= UI_UP_X - 2u && x < UI_UP_X + UI_ARROW_W + 2u)
            return UI_HIT_UP;
        if (x >= UI_DOWN_X - 2u && x < IC_SCREEN_W)
            return UI_HIT_DOWN;
    }
    return UI_HIT_NONE;
}

int ui_detail_side(uint32_t x, uint32_t y)
{
    if (x < 420u)
        return 0;
    if (y >= 224u)
        return 3;
    if (y >= 26u && y < 112u)
        return 1;
    if (y >= 119u && y < 205u)
        return 2;
    return 0;
}

int ui_detail_step(uint32_t x, uint32_t y)
{
    if (y >= 24u || x < UI_STEP_X - 2u)
        return 0;
    return x < UI_STEP_X + UI_STEP_W + 1u ? -1 : 1;
}
