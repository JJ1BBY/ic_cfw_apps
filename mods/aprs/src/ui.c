/* SPDX-License-Identifier: MIT */
/* APRS RX's list and DETAIL, drawn with the SDK's shapes and its 5 x 7 letters
 * (12 pixels a character at scale 2, 6 at scale 1). Colours:
 * Places: ui.h. The same way of drawing as ACARS RX List
 * (mods/acars/src/ui.c): one part a call, the list hidden when the radio
 * draws there. */
#include "ic705.h"
#include "ic705_radio.h"
#include "aprs_big.h"
#include "ic705_ui.h"
#include "ui.h"
#include "aprs_detail.h"
#include "aprs_geo.h"
#include "icon_draw.h"
#include "aprs_tx.h"
#include "aprs_send.h"
#ifdef IC_CFG_MSG
#include "aprs_msgui.h"
extern struct msgui aprs_msgui;
#endif
#ifdef IC_CFG_IGATE
#include "aprs_net.h"
#include "../../aprsplus/src/aprs_is.h"
#endif

enum { D_FRAME = 1u, D_ROW0 = 2u, D_BOTTOM = 2u << UI_ROWS, D_ALL = (4u << UI_ROWS) - 1u };

static uint32_t ok, shown, dirty, epoch;
static uint32_t seen_gen, seen_top, seen_freq, seen_page = 0xFFu, seen_n, seen_dtop, seen_err;
#ifndef APRS_NET_ONLY
static uint32_t seen_txf;
#endif
static int32_t seen_sel = -2, seen_own[2];
static uint32_t seen_own_ok = 2u;
static const struct tab *seen_t = (const struct tab *)1;
volatile uint32_t aprs_draws;
volatile uint32_t aprs_detail_lines;

/* For the tests' overlap check (as MAHJONG's): the box of every text, button,
 * arrow and scroll mark of the last full redraw (x, y, w, h). A full redraw
 * begins with the list's frame or the DETAIL page; aprs_layout_seq counts the
 * finished ones. aprs_redraw = 1 asks for one. */
#define UI_RECTS 160u
#ifdef APRS_BIG
int16_t (*aprs_rects)[4];                   /* from the heap (ui_big); the tests follow the pointer */
static char (*detail_lines)[DETAIL_COLS + 1];

int ui_big(void)
{
    aprs_rects = (int16_t (*)[4])ic_alloc(sizeof(int16_t[4]) * UI_RECTS);
    detail_lines = (char (*)[DETAIL_COLS + 1])ic_alloc((DETAIL_COLS + 1u) * DETAIL_MAX);
    return aprs_rects && detail_lines;
}
#else
int16_t aprs_rects[UI_RECTS][4];
#endif
volatile uint32_t aprs_nrects, aprs_layout_seq, aprs_redraw;

void ui_rec_reset(void)
{
    aprs_nrects = 0;
}

void ui_rec(int x, int y, int w, int h)
{
    uint32_t n = aprs_nrects;
    if (n < UI_RECTS && w > 0 && h > 0) {
        aprs_rects[n][0] = (int16_t)x;
        aprs_rects[n][1] = (int16_t)y;
        aprs_rects[n][2] = (int16_t)w;
        aprs_rects[n][3] = (int16_t)h;
        aprs_nrects = n + 1u;
    }
}

/* APRS MSG's pages (msg_ui.c) draw with these too: shared there, private elsewhere */
#ifdef IC_CFG_MSG
#define UI_SHARE
#define txt ui_txt
#define two ui_two
#define put ui_put
#define side ui_side
#include "aprs_msgui.h"
#else
#define UI_SHARE static
#endif

/* ic_gfx_text with its box: 6 * scale a character less the last gap, 7 * scale high */
UI_SHARE uint32_t txt(uint32_t x, uint32_t y, const char *s, int scale, uint32_t argb)
{
    uint32_t e = ic_gfx_text(x, y, s, scale, argb);
    if (e > x)
        ui_rec((int)x, (int)y, (int)(e - x) - scale, 7 * scale);
    return e;
}

static void btn(uint32_t x, uint32_t y, uint32_t w, uint32_t h, int style, int state)
{
    ic_ui_button(x, y, w, h, style, state, 0, 0);
    ui_rec((int)x, (int)y, (int)w, (int)h);
}

/* the side buttons (sdk/src/gfx.c: x 422, 55 wide; y 26 and 119, 86 high; back y 226, 43 high) */
UI_SHARE void side(int up, int down, int back)
{
    ic_ui_side_buttons(up, down, back);
    if (up)
        ui_rec(422, 26, 55, 86);
    if (down)
        ui_rec(422, 119, 55, 86);
    if (back)
        ui_rec(422, 226, 55, 43);
}

void ui_open(void)
{
    ok = (uint32_t)ic_overlay_open(0, IC_SCREEN_H);
    ic_log_u32("aprs.colours", ok ? (uint32_t)ic_gfx_colors() : 0u);
}

UI_SHARE void two(char *o, uint32_t v)
{
    o[0] = (char)('0' + v / 10u % 10u);
    o[1] = (char)('0' + v % 10u);
}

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
    aprs_nrects = 0;
    ic_gfx_fill(0, UI_TOP, IC_SCREEN_W, UI_H, IC_COL_BG);
    ic_gfx_fill(0, UI_TOP, IC_SCREEN_W, 1, IC_COL_FRAME);
    txt(UI_TIME_X, UI_HEAD_Y, "TIME", 1, IC_COL_TEXT_SUB);
    txt(UI_CALL_X, UI_HEAD_Y, "STATION", 1, IC_COL_TEXT_SUB);
    txt(UI_KM_X + 48u - 12u, UI_HEAD_Y, "km", 1, IC_COL_TEXT_SUB);
    txt(UI_TEXT_X, UI_HEAD_Y, "COMMENT", 1, IC_COL_TEXT_SUB);
}

/* an arrow toward a bearing in a 16 x 16 box at (x, y) */
static void bearing_arrow(uint32_t x, uint32_t y, uint32_t b, uint32_t ink)
{
    const int32_t sn = aprs_geo_sin(b), cs = aprs_geo_cos(b);
    const int cx = (int)x + 8, cy = (int)y + 8;
    ui_rec((int)x, (int)y + 1, 16, 15);
    const int tx = cx + (7 * sn >> 14), ty = cy - (7 * cs >> 14);
    ic_gfx_line(cx - (7 * sn >> 14), cy + (7 * cs >> 14), tx, ty, ink);
    ic_gfx_tri(tx, ty, cx + (1 * sn >> 14) + (4 * cs >> 14), cy - (1 * cs >> 14) + (4 * sn >> 14),
               cx + (1 * sn >> 14) - (4 * cs >> 14), cy - (1 * cs >> 14) - (4 * sn >> 14), ink);
}

static void row(const struct ui_state *s, uint32_t i)
{
    const uint32_t y = UI_ROW_Y + UI_ROW_H * i;
    const struct tab *t = s->t;
    if (!t) {
        ic_gfx_fill(0, y, IC_SCREEN_W, UI_ROW_H, IC_COL_BG);
        if (i == 0)
            txt(UI_CALL_X, y + 1u, "NO MEMORY", 2, IC_COL_WARN);
        return;
    }
    const uint32_t at = s->top + i;
    if (at >= t->n) {
        ic_gfx_fill(0, y, UI_SCROLL_X - 2u, UI_ROW_H, IC_COL_BG);
        if (i == 0 && t->n == 0)
            txt(UI_CALL_X, y + 1u, "NO STATIONS YET", 2, IC_COL_TEXT_SUB);
    } else {
        const uint32_t slot = t->order[at];
        const struct tab_entry *e = &t->e[slot];
        const int sel = (int32_t)slot == s->sel;
#ifdef IC_CFG_IGATE
        const uint32_t ink = sel ? IC_COL_TEXT_ON_LIGHT : e->to_me ? IC_COL_ORANGE : s->net_slot[slot] ? 0xFF80B0FFu : IC_COL_TEXT;
#else
        const uint32_t ink = sel ? IC_COL_TEXT_ON_LIGHT : e->to_me ? IC_COL_ORANGE : IC_COL_TEXT;
#endif
        const uint32_t sub = sel ? IC_COL_TEXT_ON_LIGHT : IC_COL_TEXT_SUB;
        ic_gfx_fill(0, y, UI_SCROLL_X - 2u, UI_ROW_H, sel ? IC_COL_SELECT : IC_COL_BG);
        char b[UI_TEXT_COLS + 1u];
        two(b, e->hh);
        b[2] = ':';
        two(b + 3, e->mm);
        b[5] = 0;
        txt(UI_TIME_X, y + 1u, b, 2, sub);
        txt(UI_CALL_X, y + 1u, e->name, 2, ink);
        uint32_t km, brg;
        int32_t dx, dy;
        if (detail_reach(e, (int)s->own_ok, s->own, &km, &brg, &dx, &dy)) {
            char d[5] = "    ";
            uint32_t p = 4;
            do {
                d[--p] = (char)('0' + km % 10u);
                km /= 10u;
            } while (km);
            txt(UI_KM_X, y + 1u, d, 2, ink);
            if (dx || dy)
                bearing_arrow(UI_BEARING_X, y, brg, ink);
        } else {
            txt(UI_KM_X, y + 1u, "----", 2, sub);
        }
        detail_row_text(e, b, UI_TEXT_COLS);
        txt(UI_TEXT_X, y + 1u, b, 2, e->to_me && !sel ? IC_COL_ORANGE : sub);
    }
    ic_gfx_fill(UI_SCROLL_X, y, 6, UI_ROW_H, IC_COL_BG);
    if (t->n > UI_ROWS) {
        const uint32_t all = UI_ROW_H * UI_ROWS;
        uint32_t a = UI_ROW_Y + all * s->top / t->n, b = UI_ROW_Y + all * (s->top + UI_ROWS) / t->n;
        uint32_t y0 = a > y ? a : y, y1 = b < y + UI_ROW_H ? b : y + UI_ROW_H;
        if (y1 > y0)
            ic_gfx_fill(UI_SCROLL_X, y0, 6, y1 - y0, IC_COL_SCROLL);
    }
}

static void arrow(uint32_t x, int up, int on)
{
    const uint32_t ink = on ? IC_COL_TEXT : IC_COL_TEXT_OFF;
    const int cx = (int)(x + UI_ARROW_W / 2u), cy = (int)(UI_BOT_Y + UI_BOT_H / 2u);
    btn(x, UI_BOT_Y, UI_ARROW_W, UI_BOT_H, IC_BTN_DARK, on ? IC_STATE_NORMAL : IC_STATE_OFF);
    if (up)
        ic_gfx_tri(cx - 6, cy + 4, cx + 6, cy + 4, cx, cy - 5, ink);
    else
        ic_gfx_tri(cx - 6, cy - 4, cx + 6, cy - 4, cx, cy + 5, ink);
}

static void bottom(const struct ui_state *s)
{
    const struct tab *t = s->t;
    const uint32_t n = t ? t->n : 0u;
    const uint32_t y0 = UI_ROW_Y + UI_ROW_H * UI_ROWS;
    ic_gfx_fill(0, y0, IC_SCREEN_W, UI_TOP + UI_H - y0, IC_COL_BG);
    btn(UI_DETAIL_X, UI_BOT_Y, UI_DETAIL_W, UI_BOT_H, IC_BTN_DARK, s->sel >= 0 ? IC_STATE_NORMAL : IC_STATE_OFF);
    txt(UI_DETAIL_X + 9u, UI_BOT_Y + 5u, "DETAIL", 2, s->sel >= 0 ? IC_COL_TEXT : IC_COL_TEXT_OFF);
    char b[17], *f = b;
    const uint32_t khz = s->freq_hz / 1000u;
    if (khz >= 1000000u)                     /* "1294.000" */
        *f++ = (char)('0' + khz / 1000000u % 10u);
    f[0] = khz >= 100000u ? (char)('0' + khz / 100000u % 10u) : ' ';
    two(f + 1, khz / 1000u);
    f[3] = '.';
    f[4] = (char)('0' + khz / 100u % 10u);
    two(f + 5, khz);
    f[7] = 0;
    txt(khz >= 1000000u ? UI_FREQ4_X : UI_FREQ_X, UI_BOT_Y + 5u, b, 2, IC_COL_TEXT);
#ifdef APRS_NO_MAP
    /* [MSG]: the messages page; orange while a message to us is not read */
    btn(UI_MAP_X, UI_BOT_Y, UI_MAP_W, UI_BOT_H, IC_BTN_DARK, s->msg_unread ? IC_STATE_ON_ORANGE : IC_STATE_NORMAL);
    txt(UI_MAP_X + (UI_MAP_W - 36u) / 2u, UI_BOT_Y + 5u, "MSG", 2, IC_COL_TEXT);
#else
    btn(UI_MAP_X, UI_BOT_Y, UI_MAP_W, UI_BOT_H, IC_BTN_DARK, IC_STATE_NORMAL);
    /* without a GPS fix: grey letters, still a button (the map opens on Tokyo station) */
    txt(UI_MAP_X + (UI_MAP_W - 36u) / 2u, UI_BOT_Y + 5u, "MAP", 2, s->gps_fix ? IC_COL_TEXT : IC_COL_TEXT_SUB);
#endif
    /* LOG.TXT could not be written: a warning in the heading row, right */
    ic_gfx_fill(UI_NOLOG_X, UI_HEAD_Y, 36, 8, IC_COL_BG);
    if (s->log_err)
        txt(UI_NOLOG_X, UI_HEAD_Y, "NO LOG", 1, IC_COL_WARN);
#if defined(IC_CFG_MSG) && !defined(APRS_NO_MAP)
    /* APRS PLUS with messages: [MSG] always here (orange while a message to us is not read) */
    btn(UI_MSG_X, UI_BOT_Y, UI_MSG_W, UI_BOT_H, IC_BTN_DARK, s->msg_unread ? IC_STATE_ON_ORANGE : IC_STATE_NORMAL);
    txt(UI_MSG_X + (UI_MSG_W - ic_gfx_text_width("MSG", 2)) / 2u, UI_BOT_Y + 5u, "MSG", 2, IC_COL_TEXT);
    if (0) {
#elif defined(APRS_NO_MAP)
    if (0) {                                /* [MSG] shows the messages to us instead */
#else
    if (t && t->unread) {
#endif
        /* messages to me not opened yet: an orange mark (touch it: the newest one's DETAIL) */
        uint32_t k = 0;
        b[k++] = 'M';
        b[k++] = 'S';
        b[k++] = 'G';
        b[k++] = ' ';
        num(b + k, t->unread > 99u ? 99u : t->unread);
        btn(UI_MSG_X, UI_BOT_Y, UI_MSG_W, UI_BOT_H, IC_BTN_DARK, IC_STATE_ON_ORANGE);
        txt(UI_MSG_X + (UI_MSG_W - ic_gfx_text_width(b, 2)) / 2u, UI_BOT_Y + 5u, b, 2, IC_COL_TEXT);
    }
#ifdef APRS_NET_ONLY
    /* [NET]: grey letters while the network is off, an orange button once logged in */
    btn(UI_TX_X, UI_BOT_Y, UI_TX_W, UI_BOT_H, IC_BTN_DARK, s->net_link == 2u ? IC_STATE_ON_ORANGE : IC_STATE_NORMAL);
    txt(UI_TX_X + (UI_TX_W - 34u) / 2u, UI_BOT_Y + 5u, "NET", 2, s->net_on ? IC_COL_TEXT : IC_COL_TEXT_SUB);
    ic_gfx_fill(330, UI_HEAD_Y - 1u, 50, 9, IC_COL_BG);
    if (s->net_on)
        txt(331, UI_HEAD_Y, s->net_link == 2u ? "APRS-IS" : "NET...", 1, IC_COL_ORANGE);
#else
    /* [TX]: grey letters while sending is off, orange while on, red while a beacon goes out */
    {
        const int sending = s->tx_step >= STEP_KEYED;
        btn(UI_TX_X, UI_BOT_Y, UI_TX_W, UI_BOT_H, IC_BTN_DARK, s->tx_on && !sending ? IC_STATE_ON_ORANGE : IC_STATE_NORMAL);
        if (sending)
            ic_gfx_fill(UI_TX_X + 2u, UI_BOT_Y + 2u, UI_TX_W - 4u, UI_BOT_H - 4u, IC_COL_TX_RED);
        txt(UI_TX_X + (UI_TX_W - 22u) / 2u, UI_BOT_Y + 5u, "TX", 2, s->tx_on ? IC_COL_TEXT : IC_COL_TEXT_SUB);
        ic_gfx_fill(330, UI_HEAD_Y - 1u, 50, 9, IC_COL_BG);
        if (sending) {
            ic_gfx_fill(330, UI_HEAD_Y - 1u, 50, 9, IC_COL_TX_RED);
            txt(335, UI_HEAD_Y, "APRS TX", 1, IC_COL_TEXT);
        }
#ifdef IC_CFG_BEACON
        else if (s->auto_on) {              /* beacons by themselves are on: "AUTO 10M" / "AUTO SB" in orange */
            char a[10] = "AUTO SB";
            if (!s->smart) {
                const uint32_t k = 5u + num(a + 5, s->auto_min);
                a[k] = 'M';
                a[k + 1u] = 0;
            }
            txt(331, UI_HEAD_Y, a, 1, IC_COL_ORANGE);
        }
#endif
#ifdef IC_CFG_IGATE
        /* the network: "NET" in the heading row, grey while trying, orange once logged in */
        ic_gfx_fill(388, UI_HEAD_Y - 1u, 20, 9, IC_COL_BG);
        if (s->net_on)
            txt(389, UI_HEAD_Y, "NET", 1, s->net_link == 2u ? IC_COL_ORANGE : IC_COL_TEXT_SUB);
#endif
    }
#endif
    arrow(UI_UP_X, 1, s->top > 0);
    arrow(UI_DOWN_X, 0, s->top + UI_ROWS < n);
    if (n > UI_ROWS) {                      /* the scroll mark (drawn row by row in row()) as one box */
        const uint32_t all = UI_ROW_H * UI_ROWS;
        const uint32_t a = UI_ROW_Y + all * s->top / n, b = UI_ROW_Y + all * (s->top + UI_ROWS) / n;
        ui_rec(UI_SCROLL_X, (int)a, 6, (int)(b - a));
    }
}

static void step_button(uint32_t x, int up, int on)
{
    const uint32_t ink = on ? IC_COL_TEXT : IC_COL_TEXT_OFF;
    const int cx = (int)(x + UI_STEP_W / 2u), cy = 12;
    btn(x, 1, UI_STEP_W, 21, IC_BTN_DARK, on ? IC_STATE_NORMAL : IC_STATE_OFF);
    if (up)
        ic_gfx_tri(cx - 6, cy + 4, cx + 6, cy + 4, cx, cy - 5, ink);
    else
        ic_gfx_tri(cx - 6, cy - 4, cx + 6, cy - 4, cx, cy + 5, ink);
}

static void detail(const struct ui_state *s)
{
#ifdef APRS_BIG
    char (*const lines)[DETAIL_COLS + 1] = detail_lines;
#else
    static char lines[DETAIL_MAX][DETAIL_COLS + 1];
#endif
    char b[16];
    aprs_nrects = 0;
    ic_ui_panel();
    ic_gfx_fill(0, 0, IC_SCREEN_W, 24, IC_COL_TITLE_BG);
    ic_gfx_fill(0, 23, IC_SCREEN_W, 1, IC_COL_FRAME);
    txt(205, 5, "DETAIL", 2, IC_COL_TEXT);
    if (!s->t || s->sel < 0) {
        side(0, 0, 1);
    } else {
        const struct tab_entry *e = &s->t->e[s->sel];
        uint32_t at = 0;
        while (at < s->t->n && s->t->order[at] != (uint32_t)s->sel)
            at++;
        uint32_t k = num(b, at + 1u);
        b[k++] = '/';
        num(b + k, s->t->n);
        txt(UI_STEP_X - 6u - ic_gfx_text_width(b, 2), 5, b, 2, IC_COL_TEXT_SUB);
#ifndef APRS_NO_MAP
        btn(UI_DMAP_X, 1, UI_DMAP_W, 21, IC_BTN_DARK, e->has_pos ? IC_STATE_NORMAL : IC_STATE_OFF);
        txt(UI_DMAP_X + (UI_DMAP_W - 18u) / 2u, 8, "MAP", 1, e->has_pos ? IC_COL_TEXT : IC_COL_TEXT_OFF);
#endif
        step_button(UI_STEP_X, 1, at > 0);
        step_button(UI_STEP_X + UI_STEP_W + 2u, 0, at + 1u < s->t->n);
        const uint32_t n = detail_build(e, (int)s->own_ok, s->own, lines);
        aprs_detail_lines = n;
        const uint32_t top = s->detail_top < n ? s->detail_top : 0u;
        for (uint32_t l = 0; l < UI_DETAIL_SHOWN && top + l < n; l++) {
            const uint32_t li = top + l;
            /* the first line (the name) in white, the message line in orange when it is to me */
            uint32_t ink = IC_COL_TEXT;
            if (e->to_me && lines[li][0] == 'M' && lines[li][1] == 'S' && lines[li][2] == 'G')
                ink = IC_COL_ORANGE;
            if (lines[li][0] == 'R' && lines[li][1] == 'A' && lines[li][2] == 'W' && !lines[li][3])
                ink = IC_COL_TEXT_SUB;
            txt(4, UI_DETAIL_Y + UI_DETAIL_LH * l, lines[li], 2, ink);
        }
        side(top > 0 ? 1 : 0, top + UI_DETAIL_SHOWN < n ? 1 : 0, 1);
        uint32_t len0 = 0;
        while (lines[0][len0])
            len0++;
        /* its picture at the end of the first line (x 396..412), when the line leaves room */
        if (top == 0 && len0 <= 32u && (e->sym_table || e->has_pos)) {
            icon_draw(404, 35, e->sym_table, e->sym_code);
            ui_rec(396, 27, 17, 17);
        }
    }
    ic_overlay_window(0, IC_SCREEN_H);
    ic_overlay_show(1);
    shown = 1;
}

UI_SHARE char *put(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    *p = 0;
    return p;
}

#ifndef APRS_NET_ONLY
/* "144.660" */
static char *mhz(char *p, uint32_t hz)
{
    const uint32_t khz = hz / 1000u;
    if (khz >= 1000000u)
        *p++ = (char)('0' + khz / 1000000u % 10u);
    if (khz >= 100000u)
        *p++ = (char)('0' + khz / 100000u % 10u);
    if (khz >= 10000u)
        *p++ = (char)('0' + khz / 10000u % 10u);
    *p++ = (char)('0' + khz / 1000u % 10u);
    *p++ = '.';
    *p++ = (char)('0' + khz / 100u % 10u);
    two(p, khz);
    p[2] = 0;
    return p + 2;
}
#endif

#ifndef APRS_NET_ONLY
/* why the last beacon was not sent (WHY_* in aprs_send.h), at most 27 characters */
static const char *why_text(uint32_t why)
{
    static const char *const t[] = {"-", "TX IS OFF", "T7 NOT READY", "NO CALL SIGN", "OFF THE APRS FREQUENCY",
                                    "NO POSITION", "ONE A MINUTE: WAIT", "30 AN HOUR: WAIT", "CHANNEL BUSY",
                                    "LOCKED: START APRS AGAIN", "RADIO WAS SENDING", "FM NOT SET", "BAD PATH",
                                    "DUALWATCH OR SATELLITE ON", "NOT ALLOWED BY THE RADIO"};
    return why < sizeof t / sizeof t[0] ? t[why] : "?";
}

#endif

#define TX_LX 4u                             /* the names */
#define TX_VX 88u                            /* the values: 27 characters to x 411 */
#define TX_COLS 27u

static void tx_line(uint32_t l, const char *name, const char *value, uint32_t ink)
{
    char b[TX_COLS + 1];
    uint32_t i = 0;
    while (value[i] && i < TX_COLS) {
        b[i] = value[i];
        i++;
    }
    b[i] = 0;
    txt(TX_LX, UI_DETAIL_Y + UI_DETAIL_LH * l, name, 2, IC_COL_TEXT_SUB);
    txt(TX_VX, UI_DETAIL_Y + UI_DETAIL_LH * l, b, 2, ink);
}

#ifdef IC_CFG_IGATE
/* the APRS NET page (UI_NET_PAGE): the WLAN (or the wired LAN), the server, the state, [NET: OFF/ON] */
static void netpage(const struct ui_state *s)
{
    static const char *const wl[] = {"OFF", "ACCESS POINT: NOT USED", "STATION: JOINING", "STATION: UP"};
    static const char *const lan[] = {"OFF", "?", "NOT CONNECTED YET", "UP"};
    const char *const kind = ic_net_kind_name();
    const char *const *const link = ic_radio_info()->net == IC_NET_KIND_LAN ? lan : wl;
    static const char *const why[] = {"-", "COULD NOT CONNECT", "SERVER WENT SILENT", "NO ANSWER TO LOGIN", "CLOSED",
                                      " WENT DOWN", "TURNED OFF"};   /* 5: after the network's name */
    struct net_view v;
    char b[48], *p;
    net_view(&v);
    aprs_nrects = 0;
    ic_ui_panel();
    ic_ui_title("APRS NET", 0);
    const int up = v.wlan == 3;
    tx_line(0, kind, v.wlan >= 0 && v.wlan <= 3 ? link[v.wlan] : "?", up ? IC_COL_TEXT : IC_COL_WARN);
    tx_line(1, "SERVER", v.server[0] ? v.server : "NOT SET", v.server[0] ? IC_COL_TEXT : IC_COL_WARN);
    p = b + num(b, v.port);
    if (v.ip) {
        p = put(p, "  ");
        for (int k = 24; k >= 0; k -= 8) {
            p += num(p, v.ip >> k & 255u);
            if (k)
                *p++ = '.';
        }
        *p = 0;
    }
    tx_line(2, "PORT", b, IC_COL_TEXT);
    p = put(b, v.call[0] ? v.call : "NOT SET");
    if (v.call[0])
        put(p, v.is_state == IS_VERIFIED ? "  VERIFIED" : v.pass_set ? "  PASSCODE SET" : "  RECEIVE ONLY");
    tx_line(3, "CALL", b, v.call[0] ? IC_COL_TEXT : IC_COL_WARN);
    const char *state = "OFF";
    uint32_t ink = IC_COL_TEXT_SUB;
    if (s->net_on) {
        ink = IC_COL_ORANGE;
        switch (v.is_state) {
        case IS_WAIT_NET:
            put(put(b, "WAITING FOR THE "), kind);
            state = b;
            break;
        case IS_IDLE:
            p = put(b, "NEXT TRY IN ");
            p += num(p, v.retry_s);
            put(p, " S");
            state = b;
            break;
        case IS_CONNECTING:
            state = "CONNECTING";
            break;
        case IS_LOGIN:
            state = "LOGIN SENT";
            break;
        case IS_RXONLY:
            state = "CONNECTED: RECEIVE ONLY";
            break;
        case IS_VERIFIED:
            state = "CONNECTED: VERIFIED";
            break;
        default:
            state = v.call[0] && v.server[0] ? "STARTING" : "NOT SET UP";
            break;
        }
    }
    tx_line(4, "STATE", state, ink);
    {
        static char c[28];
        p = c + num(c, v.lines);
        p = put(p, "  SHOWN ");
        p += num(p, v.net_heard);
        p = put(p, "  CONN ");
        num(p, v.connects);
        tx_line(5, "LINES", c, IC_COL_TEXT);
    }
    {
        static char e[28];
        p = put(put(e, v.why == 5u ? kind : ""), v.why < 7u ? why[v.why] : "?");
        if (v.err) {                         /* the network API's value (IC_NET_E_*) */
            p = put(p, " ");
            *p++ = '-';
            num(p, (uint32_t)-v.err);
        }
        tx_line(6, "ENDED", e, v.why > 0u && v.why < 6u ? IC_COL_WARN : IC_COL_TEXT);
    }
    tx_line(7, "LAST", v.last[0] ? v.last : "-", IC_COL_TEXT_SUB);
    {                                        /* "ON  12 SENT  3 NOT" / "OFF" / "NEEDS A PASSCODE" */
        static char g[28];
        p = put(g, s->net_on && aprs_net_igate ? "ON  " : !v.gate_ok ? "NOT USED  " : !v.pass_set ? "NEEDS PASSCODE  "
                                                                                                       : "OFF  ");
        p += num(p, v.gated);
        p = put(p, " SENT ");
        p += num(p, v.not_gated + v.gate_drop);
        put(p, " NOT");
        tx_line(8, "IGATE", g, aprs_net_igate ? IC_COL_ORANGE : IC_COL_TEXT_SUB);
    }
    {                                        /* our position to APRS-IS */
        static char q[28];
        p = put(q, !v.pos_on ? "OFF  " : !v.pos_ok ? "NO POSITION  " : "EVERY 30 MIN  ");
        p += num(p, v.pos_sent);
        put(p, " SENT");
        tx_line(9, "POS", q, v.pos_on && v.pos_sent ? IC_COL_TEXT : IC_COL_TEXT_SUB);
    }
    if (s->net_on)
        ui_rec((int)UI_TXON_X - 3, (int)UI_TXB_Y - 3, (int)UI_TXON_W + 6, (int)UI_TXB_H + 6);
    btn(UI_TXON_X, UI_TXB_Y, UI_TXON_W, UI_TXB_H, IC_BTN_DARK, s->net_on ? IC_STATE_ON_ORANGE : IC_STATE_NORMAL);
    {
        const char *t = s->net_on ? "NET: ON" : "NET: OFF";
        txt(UI_TXON_X + (UI_TXON_W - ic_gfx_text_width(t, 2)) / 2u, UI_TXB_Y + 14u, t, 2, IC_COL_TEXT);
    }
    if (v.gate_ok) {                         /* [IGATE: OFF/ON]: on only while verified */
        const int can = aprs_net_igate || v.is_state == IS_VERIFIED;
        const char *t = aprs_net_igate ? "IGATE: ON" : "IGATE: OFF";
        if (aprs_net_igate)
            ui_rec((int)UI_SEND_X - 3, (int)UI_TXB_Y - 3, (int)UI_SEND_W + 6, (int)UI_TXB_H + 6);
        btn(UI_SEND_X, UI_TXB_Y, UI_SEND_W, UI_TXB_H, IC_BTN_DARK,
            aprs_net_igate ? IC_STATE_ON_ORANGE : can ? IC_STATE_NORMAL : IC_STATE_OFF);
        txt(UI_SEND_X + (UI_SEND_W - ic_gfx_text_width(t, 2)) / 2u, UI_TXB_Y + 14u, t, 2,
            can ? IC_COL_TEXT : IC_COL_TEXT_OFF);
    }
    side(0, 0, 1);
    ic_overlay_window(0, IC_SCREEN_H);
    ic_overlay_show(1);
    shown = 1;
}

int ui_net_hit(uint32_t x, uint32_t y)
{
    if (x >= 420u)
        return y >= 224u ? 3 : 0;
    if (y < UI_TXB_Y - 2u)
        return 0;
    if (x >= UI_TXON_X && x < UI_TXON_X + UI_TXON_W)
        return 1;
    return x >= UI_SEND_X && x < UI_SEND_X + UI_SEND_W ? 2 : 0;
}
#endif

#ifdef APRS_NET_ONLY
void ui_tx_mark(void)
{
}

int ui_tx_hit(uint32_t x, uint32_t y)        /* no APRS TX page in this build */
{
    (void)x;
    (void)y;
    return 0;
}
#else
/* the APRS TX page: what would be sent, the state, [TX: OFF/ON] and [SEND NOW] */
static void txpage(const struct ui_state *s)
{
    struct send_view v;
    char b[48], *p;
    const int sending = s->tx_step >= STEP_KEYED;
    send_view(&v);
    aprs_nrects = 0;
    ic_ui_panel();
    ic_gfx_fill(0, 0, IC_SCREEN_W, 24, sending ? IC_COL_TX_RED : IC_COL_TITLE_BG);
    ic_gfx_fill(0, 23, IC_SCREEN_W, 1, IC_COL_FRAME);
    txt(199, 5, "APRS TX", 2, IC_COL_TEXT);
#ifdef IC_CFG_BEACON
    btn(UI_SETB_X, 1, UI_SETB_W, 21, IC_BTN_DARK, IC_STATE_NORMAL);
    txt(UI_SETB_X + (UI_SETB_W - ic_gfx_text_width("SETTINGS", 1)) / 2u, 8, "SETTINGS", 1, IC_COL_TEXT);
#endif
#if defined(IC_CFG_IGATE) && !defined(APRS_NET_ONLY)
    btn(UI_NETB_X, 1, UI_NETB_W, 21, IC_BTN_DARK, s->net_link == 2u ? IC_STATE_ON_ORANGE : IC_STATE_NORMAL);
    txt(UI_NETB_X + (UI_NETB_W - ic_gfx_text_width("NET", 1)) / 2u, 8, "NET", 1, s->net_on ? IC_COL_TEXT : IC_COL_TEXT_SUB);
#endif
    const int call_ok = aprs_tx_call_ok(v.call);
    tx_line(0, "CALL", call_ok ? v.call : (v.call[0] ? v.call : "NOT SET"), call_ok ? IC_COL_TEXT : IC_COL_WARN);
    p = mhz(b, s->tx_hz);
    p = put(p, " FM");
    const int on_freq = s->tx_hz && s->freq_hz == s->tx_hz;
    if (!on_freq) {
        p = put(p, "  NOW ");
        mhz(p, s->freq_hz);
    } else if (s->txf_hz != s->tx_hz) {      /* split, duplex, a satellite mode: nothing is sent */
        p = put(p, "  TX ON ");
        if (s->txf_hz)
            mhz(p, s->txf_hz);
        else
            put(p, "?");
    }
    tx_line(1, "FREQ", s->tx_hz ? b : "NOT SET", on_freq && s->txf_hz == s->tx_hz ? IC_COL_TEXT : IC_COL_WARN);
    if (s->own_ok) {                         /* as it goes out: the blanked digits as spaces, here '_' */
        const struct aprs_tx_station st = {"", "", '/', '>', v.amb, ""};
        char info[24];
        aprs_tx_position_text(s->own[0] * 100, s->own[1] * 100, &st, info, sizeof info);
        for (uint32_t i = 0; i < 8u; i++)
            b[i] = info[1u + i] == ' ' ? '_' : info[1u + i];
        b[8] = ' ';
        for (uint32_t i = 0; i < 9u; i++)
            b[9u + i] = info[10u + i] == ' ' ? '_' : info[10u + i];
        b[18] = 0;
    }
    tx_line(2, "POS", s->own_ok ? b : "NOT KNOWN", s->own_ok ? IC_COL_TEXT : IC_COL_WARN);
    /* the path and the text: up to 31 characters each (the settings), on two lines when over 27 */
    uint32_t pl = 0, cl = 0;
    while (v.path[pl])
        pl++;
    while (v.comment[cl])
        cl++;
    tx_line(3, "PATH", v.path[0] ? v.path : "(DIRECT)", IC_COL_TEXT);
    if (pl > TX_COLS)
        tx_line(4, "", v.path + TX_COLS, IC_COL_TEXT);
    b[0] = v.sym[0];
    b[1] = v.sym[1];
    b[2] = 0;
    tx_line(5, "SYMBOL", b, IC_COL_TEXT);
    icon_draw(TX_VX + 44, (int)(UI_DETAIL_Y + UI_DETAIL_LH * 5u) + 7, v.sym[0], v.sym[1]);
    ui_rec((int)TX_VX + 36, (int)(UI_DETAIL_Y + UI_DETAIL_LH * 5u) - 1, 17, 17);
    tx_line(6, "TEXT", v.comment[0] ? v.comment : "-", IC_COL_TEXT);
    if (cl > TX_COLS)
        tx_line(7, "", v.comment + TX_COLS, IC_COL_TEXT);
    num(b, s->tx_sent);
#ifdef IC_CFG_BEACON
    p = b + num(b, s->tx_sent);
    if (s->auto_on && s->auto_left_s) {     /* "3  NEXT IN 8 MIN" (minutes begun: 1 in the last minute) */
        p = put(p, "  NEXT IN ");
        p += num(p, (s->auto_left_s + 59u) / 60u);
        put(p, " MIN");
    }
#endif
    tx_line(8, "SENT", b, IC_COL_TEXT);
    const char *state = "OFF";
    uint32_t ink = IC_COL_TEXT_SUB;
    if (s->tx_locked) {
        state = "LOCKED";
        ink = IC_COL_WARN;
    } else if (sending) {
        state = "SENDING";
        ink = IC_COL_TX_RED;
    } else if (s->tx_step != STEP_IDLE) {
        state = "WAITING FOR A CLEAR CHANNEL";
        ink = IC_COL_ORANGE;
    } else if (s->tx_on) {
        state = s->tx_ready ? "ON: SEND NOW" : "ON: PREPARING T7";
        ink = IC_COL_ORANGE;
#ifdef IC_CFG_BEACON
        if (s->auto_on && s->tx_ready) {
            static char a[28];
            char *q;
            if (s->smart) {                 /* "ON: SMART 45 KM/H" / "ON: SMART STOPPED" */
                q = put(a, "ON: SMART ");
                if (s->smart_ok && s->smart_kmh10 >= 10u) {
                    q += num(q, (s->smart_kmh10 + 5u) / 10u);
                    put(q, " KM/H");
                } else {
                    put(q, s->smart_ok ? "STOPPED" : "NO SPEED");
                }
            } else {
                q = put(a, "ON: AUTO EVERY ");
                q += num(q, s->auto_min);
                put(q, " MIN");
            }
            state = s->auto_left_s ? a : "AUTO IS DUE: WAITING";
        }
#endif
    }
    tx_line(9, "STATE", state, ink);
    /* the last request: sent, or why not (nothing while one is on its way) */
    const int busy = s->tx_step != STEP_IDLE;
#ifdef IC_CFG_BEACON
    if (!busy && s->auto_on && s->auto_wait)   /* a due beacon waits: for what */
        tx_line(10, "WAITS", why_text(s->auto_wait), IC_COL_WARN);
    else
#endif
    tx_line(10, "LAST", busy ? "-" : s->tx_why ? why_text(s->tx_why) : (s->tx_sent ? "SENT" : "-"),
            s->tx_why && !busy ? IC_COL_WARN : IC_COL_TEXT);
    if (s->tx_on && !s->tx_locked)           /* the ring of a button that is on: 3 pixels around it */
        ui_rec((int)UI_TXON_X - 3, (int)UI_TXB_Y - 3, (int)UI_TXON_W + 6, (int)UI_TXB_H + 6);
    btn(UI_TXON_X, UI_TXB_Y, UI_TXON_W, UI_TXB_H, IC_BTN_DARK,
        s->tx_locked ? IC_STATE_OFF : s->tx_on ? IC_STATE_ON_ORANGE : IC_STATE_NORMAL);
    {
        const char *t = s->tx_on ? "TX: ON" : "TX: OFF";
        txt(UI_TXON_X + (UI_TXON_W - ic_gfx_text_width(t, 2)) / 2u, UI_TXB_Y + 14u, t, 2,
            s->tx_locked ? IC_COL_TEXT_OFF : IC_COL_TEXT);
    }
#ifdef IC_CFG_BEACON
    {                                        /* [AUTO: OFF] / [AUTO: ON]: only while sending is on */
        const int ok = s->tx_on && !s->tx_locked;
        const char *t = s->auto_on ? "AUTO: ON" : "AUTO: OFF";
        if (s->auto_on)
            ui_rec((int)UI_AUTO_X - 3, (int)UI_TXB_Y - 3, (int)UI_AUTO_W + 6, (int)UI_TXB_H + 6);
        btn(UI_AUTO_X, UI_TXB_Y, UI_AUTO_W, UI_TXB_H, IC_BTN_DARK,
            !ok ? IC_STATE_OFF : s->auto_on ? IC_STATE_ON_ORANGE : IC_STATE_NORMAL);
        txt(UI_AUTO_X + (UI_AUTO_W - ic_gfx_text_width(t, 2)) / 2u, UI_TXB_Y + 14u, t, 2,
            ok ? IC_COL_TEXT : IC_COL_TEXT_OFF);
    }
#endif
    const int can = s->tx_on && s->tx_ready && s->tx_step == STEP_IDLE && !s->tx_locked;
    btn(UI_SEND_X, UI_TXB_Y, UI_SEND_W, UI_TXB_H, IC_BTN_DARK, can ? IC_STATE_NORMAL : IC_STATE_OFF);
    txt(UI_SEND_X + (UI_SEND_W - ic_gfx_text_width("SEND NOW", 2)) / 2u, UI_TXB_Y + 14u, "SEND NOW", 2,
        can ? IC_COL_TEXT : IC_COL_TEXT_OFF);
    side(0, 0, 1);
    ic_overlay_window(0, IC_SCREEN_H);
    ic_overlay_show(1);
    shown = 1;
}

#ifdef IC_CFG_BEACON
static void set_row(uint32_t r, const char *name, const char *value, int live)
{
    const uint32_t y = UI_SET_Y + UI_SET_H * r;
    btn(4, y, UI_SET_W, UI_SET_H - 2u, IC_BTN_DARK, IC_STATE_NORMAL);
    txt(14, y + 7u, name, 2, IC_COL_TEXT_SUB);
    txt(190, y + 7u, value, 2, live ? IC_COL_TEXT : IC_COL_TEXT_OFF);
}

/* the settings page (page 7): what a touch changes, saved to C:\IC-705\APRSP.SET */
static void setpage(const struct ui_state *s)
{
    static const char *const names[] = {"CAR", "HOUSE", "PERSON", "BICYCLE", "MOTORCYCLE", "TRUCK", "CAMP", "JEEP"};
    static const char *const fuzz[] = {"EXACT", "ABOUT 0.2 KM", "ABOUT 2 KM", "ABOUT 20 KM", "ABOUT 110 KM"};
    static const uint8_t minutes[] = {3, 5, 10, 20, 30, 60};
    struct send_view v;
    char b[24], *p;
    send_view(&v);
    aprs_nrects = 0;
    ic_ui_panel();
    ic_gfx_fill(0, 0, IC_SCREEN_W, 24, IC_COL_TITLE_BG);
    ic_gfx_fill(0, 23, IC_SCREEN_W, 1, IC_COL_FRAME);
    txt(240u - ic_gfx_text_width("APRS SETTINGS", 2) / 2u, 5, "APRS SETTINGS", 2, IC_COL_TEXT);
    const int smart = ic_setting_int("beacon_mode") == 1;
    set_row(0, "AUTO BY", smart ? "SPEED AND TURNS" : "FIXED INTERVAL", 1);
    int32_t k = ic_setting_int("beacon");
    p = b + num(b, minutes[k < 0 ? 0 : k > 5 ? 5 : k]);
    put(p, " MIN");
    set_row(1, "INTERVAL", b, !smart);
    p = b + num(b, (uint32_t)ic_setting_int("sb_slow"));
    put(p, " KM/H");
    set_row(2, "STOPPED BELOW", b, smart);
    k = ic_setting_int("tx_symbol");
    set_row(3, "SYMBOL", names[k < 0 ? 0 : k > 7 ? 7 : k], 1);
    icon_draw(392, (int)(UI_SET_Y + UI_SET_H * 3u) + 15, v.sym[0], v.sym[1]);
    ui_rec(384, (int)(UI_SET_Y + UI_SET_H * 3u) + 7, 17, 17);
    k = ic_setting_int("tx_ambiguity");
    set_row(4, "POSITION", fuzz[k < 0 ? 0 : k > 4 ? 4 : k], 1);
    /* not changed here: the call sign (and the path and the text) on a PC */
    const uint32_t y = UI_SET_Y + UI_SET_H * 5u;
    txt(14, y + 7u, "CALL", 2, IC_COL_TEXT_SUB);
    txt(190, y + 7u, v.call[0] ? v.call : "NOT SET", 2, IC_COL_TEXT);
    txt(4, 228, "TOUCH A LINE: THE NEXT VALUE. CALL, PATH, TEXT: APRSP.SET", 1, IC_COL_TEXT_SUB);
    static const char *const st[] = {"", "SAVING...", "SAVED TO THE CARD", "NOT SAVED (CARD?)"};
    txt(4, 246, st[s->set_state & 3u], 2, s->set_state == 3u ? IC_COL_WARN : IC_COL_TEXT_SUB);
    side(0, 0, 1);
    ic_overlay_window(0, IC_SCREEN_H);
    ic_overlay_show(1);
    shown = 1;
}

int ui_set_hit(uint32_t x, uint32_t y)
{
    if (x >= 420u)
        return y >= 224u ? 7 : -1;
    if (x < 4u || x >= 4u + UI_SET_W || y < UI_SET_Y)
        return -1;
    const uint32_t r = (y - UI_SET_Y) / UI_SET_H;
    return r < UI_SET_ROWS ? (int)r : -1;
}
#endif

/* "TX ON 144.660 MHz?" over the page (dimmed; the window's line holds about 20 characters) */
static void tx_ask(const struct ui_state *s)
{
    char b[32], *p = put(b, "TX ON ");
    p = mhz(p, s->tx_hz);
    put(p, " MHz?");
#ifdef IC_CFG_BEACON
    if (s->page == 6u) {                     /* "AUTO EVERY 10 MIN?" / "SMART BEACON ON?" */
        if (s->smart) {
            put(b, "SMART BEACON ON?");
        } else {
            p = put(b, "AUTO EVERY ");
            p += num(p, s->auto_min);
            put(p, " MIN?");
        }
    }
#endif
    ic_ui_dialog(b, "YES", "NO", -1);
    ic_overlay_show(1);
    shown = 1;
}

void ui_tx_mark(void)
{
    ic_gfx_fill(190, 1, 100, 22, IC_COL_TX_RED);
    ic_gfx_text(199, 5, "APRS TX", 2, IC_COL_TEXT);
}

int ui_tx_hit(uint32_t x, uint32_t y)
{
#ifdef IC_CFG_BEACON
    if (y < 24u && x >= UI_SETB_X && x < UI_SETB_X + UI_SETB_W)
        return 5;
#endif
#if defined(IC_CFG_IGATE) && !defined(APRS_NET_ONLY)
    if (y < 24u && x >= UI_NETB_X && x < UI_NETB_X + UI_NETB_W)
        return 6;
#endif
    if (x >= 420u)
        return y >= 224u ? 3 : 0;
    if (y < UI_TXB_Y - 2u)
        return 0;
    if (x >= UI_TXON_X && x < UI_TXON_X + UI_TXON_W)
        return 1;
    if (x >= UI_SEND_X && x < UI_SEND_X + UI_SEND_W)
        return 2;
#ifdef IC_CFG_BEACON
    if (x >= UI_AUTO_X && x < UI_AUTO_X + UI_AUTO_W)
        return 4;
#endif
    return 0;
}

#endif

/* "TUNE 144.660 MHz FM?" over the radio's screen (dimmed) */
static void ask(const struct ui_state *s)
{
    char b[24], *p = b;
    const uint32_t khz = s->tune_hz / 1000u;
    for (const char *t = "TUNE "; *t; )
        *p++ = *t++;
    if (khz >= 1000000u)
        *p++ = (char)('0' + khz / 1000000u % 10u);
    if (khz >= 100000u)
        *p++ = (char)('0' + khz / 100000u % 10u);
    if (khz >= 10000u)
        *p++ = (char)('0' + khz / 10000u % 10u);
    *p++ = (char)('0' + khz / 1000u % 10u);
    *p++ = '.';
    *p++ = (char)('0' + khz / 100u % 10u);
    two(p, khz);
    p += 2;
    for (const char *t = khz >= 1000000u ? " MHz?" : " MHz FM?"; *t; )   /* about 20 characters fit */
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
    if (aprs_redraw) {                      /* the tests: a full redraw */
        aprs_redraw = 0;
        dirty = D_ALL;
        seen_page = 0xFFu;
    }
    if (ic_launcher_epoch() != epoch) {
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
    if (s->page == 3u || s->map_busy) {     /* the map: the worker draws it; the list again after */
        dirty = D_ALL;
        seen_page = 3u;
        shown = 1;
        return;
    }
    const uint32_t gen = s->t ? s->t->gen : 0u, n = s->t ? s->t->n : 0u;
    const int moved = s->own_ok != seen_own_ok || s->own[0] != seen_own[0] || s->own[1] != seen_own[1];
#ifdef IC_CFG_MSG
    if (s->page == UI_MSG_PAGE || s->page == UI_KB_PAGE) {
        const int force = seen_page != s->page;
        seen_page = s->page;
        if (s->page == UI_MSG_PAGE)
            msgui_draw_list(&aprs_msgui, force);
        else
            msgui_draw_kb(&aprs_msgui, force);
        shown = 1;
        dirty = D_ALL;
        return;
    }
#endif
    if (s->page == 2u) {
        if (seen_page != 2u) {
            seen_page = 2u;
            ask(s);
            aprs_draws++;
        }
        dirty = D_ALL;
        return;
    }
#ifdef IC_CFG_IGATE
    if (s->page == UI_NET_PAGE) {
        static uint32_t seen_net;
        const uint32_t sum = s->net_sum ^ s->net_on << 30 ^ aprs_net_igate << 28;
        if (seen_page != UI_NET_PAGE || sum != seen_net) {
            seen_page = UI_NET_PAGE;
            seen_net = sum;
            netpage(s);
            aprs_layout_seq++;
            aprs_draws++;
        }
        dirty = D_ALL;
        return;
    }
#endif
#ifndef APRS_NET_ONLY
#ifdef IC_CFG_BEACON
    if (s->page == 7u) {
        static uint32_t seen_set;
        const uint32_t sum = (uint32_t)ic_setting_int("beacon_mode") | (uint32_t)ic_setting_int("beacon") << 2
                             | (uint32_t)ic_setting_int("sb_slow") << 6 | (uint32_t)ic_setting_int("tx_symbol") << 14
                             | (uint32_t)ic_setting_int("tx_ambiguity") << 18 | s->set_state << 22;
        if (seen_page != 7u || sum != seen_set) {
            seen_page = 7u;
            seen_set = sum;
            setpage(s);
            aprs_layout_seq++;
            aprs_draws++;
        }
        dirty = D_ALL;
        return;
    }
    if (s->page >= 4u && s->page <= 6u) {
#else
    if (s->page == 4u || s->page == 5u) {
#endif
        /* everything the page shows, in one number: drawn again when it changes */
        static uint32_t seen_tx;
#ifdef IC_CFG_BEACON
        static uint32_t seen_auto;
#ifdef IC_CFG_IGATE
        const uint32_t autos = s->auto_on | s->auto_wait << 1 | (s->auto_left_s + 59u) / 60u << 8
                               | s->smart_ok << 20 | (s->smart_kmh10 + 5u) / 10u << 21 | s->net_on << 30 | (s->net_link == 2u) << 31;
#else
        const uint32_t autos = s->auto_on | s->auto_wait << 1 | (s->auto_left_s + 59u) / 60u << 8
                               | s->smart_ok << 20 | (s->smart_kmh10 + 5u) / 10u << 21;
#endif
        if (autos != seen_auto && s->page == 4u)
            seen_tx = ~0u;
        seen_auto = autos;
#endif
        const uint32_t sum = s->tx_on | s->tx_ready << 1 | s->tx_locked << 2 | s->tx_step << 3 | s->tx_why << 6
                             | s->tx_sent << 10 | (s->freq_hz == s->tx_hz) << 20 | s->own_ok << 21
                             | (uint32_t)(s->own[0] + s->own[1]) << 22;
        if (seen_page != s->page || (s->page == 4u && (sum != seen_tx || s->freq_hz != seen_freq || s->txf_hz != seen_txf))) {
            const uint32_t was = seen_page;
            seen_tx = sum;
            seen_freq = s->freq_hz;
            seen_txf = s->txf_hz;
            seen_page = s->page;
            if (s->page == 4u || was != 4u)
                txpage(s);
#ifdef IC_CFG_BEACON
            if (s->page >= 5u)
#else
            if (s->page == 5u)
#endif
                tx_ask(s);
            else
                aprs_layout_seq++;
            aprs_draws++;
        }
        dirty = D_ALL;
        return;
    }
#endif
    if (s->page) {
        if (seen_page != 1u || gen != seen_gen || s->sel != seen_sel || s->detail_top != seen_dtop || moved) {
            seen_dtop = s->detail_top;
            seen_page = 1u;
            seen_gen = gen;
            seen_sel = s->sel;
            seen_own_ok = s->own_ok;
            seen_own[0] = s->own[0];
            seen_own[1] = s->own[1];
            detail(s);
            aprs_layout_seq++;
            aprs_draws++;
        }
        dirty = D_ALL;
        return;
    }
    if (seen_page != 0u) {
        seen_page = 0u;
        dirty = D_ALL;
        if (shown) {
            ic_overlay_show(0);
            shown = 0;
        }
    }
    if (s->t != seen_t)
        dirty |= D_ALL;
    if (gen != seen_gen || s->top != seen_top || s->sel != seen_sel || n != seen_n || moved)
        dirty |= (D_BOTTOM - D_ROW0) | D_BOTTOM;
    static uint32_t seen_fix = 2u, seen_txb = 0xFFu;
#ifdef APRS_NET_ONLY
    const uint32_t txb = s->net_on | s->net_link << 1;
#elif defined(IC_CFG_BEACON) && defined(IC_CFG_IGATE)
    const uint32_t txb = s->tx_on | (uint32_t)(s->tx_step >= STEP_KEYED) << 1 | s->auto_on << 2 | s->net_on << 3 | s->net_link << 4;
#elif defined(IC_CFG_BEACON)
    const uint32_t txb = s->tx_on | (uint32_t)(s->tx_step >= STEP_KEYED) << 1 | s->auto_on << 2;
#else
    const uint32_t txb = s->tx_on | (uint32_t)(s->tx_step >= STEP_KEYED) << 1;
#endif
#ifdef IC_CFG_MSG
    static uint32_t seen_unread = ~0u;
    if (s->msg_unread != seen_unread) {
        seen_unread = s->msg_unread;
        dirty |= D_BOTTOM;
    }
#endif
    if (s->freq_hz != seen_freq || s->log_err != seen_err || s->gps_fix != seen_fix || txb != seen_txb)
        dirty |= D_BOTTOM;
    seen_fix = s->gps_fix;
    seen_txb = txb;
    seen_own_ok = s->own_ok;
    seen_own[0] = s->own[0];
    seen_own[1] = s->own[1];
    seen_t = s->t;
    seen_gen = gen;
    seen_top = s->top;
    seen_sel = s->sel;
    seen_n = n;
    seen_freq = s->freq_hz;
    seen_err = s->log_err;
    if (!dirty) {
        if (!shown) {
            ic_overlay_window(UI_TOP, UI_H);
            ic_overlay_show(1);
            shown = 1;
        }
        return;
    }
    if (dirty & D_FRAME) {
        frame();
        dirty = D_ALL & ~D_FRAME;
    } else if (dirty & D_BOTTOM) {
        bottom(s);
        dirty &= ~D_BOTTOM;
    } else {
        for (uint32_t i = 0; i < UI_ROWS; i++)
            if (dirty & (D_ROW0 << i)) {
                row(s, i);
                dirty &= ~(D_ROW0 << i);
                break;
            }
    }
    if (!dirty)
        aprs_layout_seq++;                  /* the list is whole again */
    aprs_draws++;
}

int ui_hit(uint32_t x, uint32_t y, uint32_t *row_out)
{
    if (y < UI_TOP)
        return UI_HIT_NONE;
    if (y >= UI_ROW_Y && y < UI_ROW_Y + UI_ROW_H * UI_ROWS && x < UI_SCROLL_X - 2u) {
        *row_out = (y - UI_ROW_Y) / UI_ROW_H;
        return UI_HIT_ROW;
    }
    if (y >= UI_BOT_Y - 2u) {
        if (x >= UI_DETAIL_X && x < UI_DETAIL_X + UI_DETAIL_W)
            return UI_HIT_DETAIL;
        if (x >= UI_FREQ_X - 4u && x < UI_FREQ_X + 7u * 12u + 4u)
            return UI_HIT_FREQ;
        if (x >= UI_MSG_X && x < UI_MSG_X + UI_MSG_W)
            return UI_HIT_MSG;
        if (x >= UI_MAP_X && x < UI_MAP_X + UI_MAP_W)
            return UI_HIT_MAP;
        if (x >= UI_TX_X - 2u && x < UI_TX_X + UI_TX_W + 2u)
            return UI_HIT_TX;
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

int ui_detail_map(uint32_t x, uint32_t y)
{
#ifdef APRS_NO_MAP
    (void)x;
    (void)y;
    return 0;
#else
    return y < 24u && x >= UI_DMAP_X && x < UI_DMAP_X + UI_DMAP_W;
#endif
}

/* the map's column: the side buttons' places (back at y 226) and three more above */
void ui_map_column(uint32_t z, uint32_t zmax, uint32_t gps_ok)
{
    side(0, 0, 1);                          /* clears x 420.. from y 24, the back button */
    ic_gfx_fill(420, 0, 59, 24, IC_COL_BG);
    ic_gfx_fill(419, 0, 1, IC_SCREEN_H, IC_COL_FRAME);
    btn(422, 4, 55, 56, IC_BTN_DARK, z < zmax ? IC_STATE_NORMAL : IC_STATE_OFF);
    txt(443, 25, "+", 2, z < zmax ? IC_COL_TEXT : IC_COL_TEXT_OFF);
    btn(422, 66, 55, 56, IC_BTN_DARK, z > 0 ? IC_STATE_NORMAL : IC_STATE_OFF);
    txt(443, 87, "-", 2, z > 0 ? IC_COL_TEXT : IC_COL_TEXT_OFF);
    btn(422, 128, 55, 44, IC_BTN_DARK, gps_ok ? IC_STATE_NORMAL : IC_STATE_OFF);
    txt(431, 143, "GPS", 2, gps_ok ? IC_COL_TEXT : IC_COL_TEXT_OFF);
    ic_overlay_show(1);
}

int ui_map_hit(uint32_t x, uint32_t y)
{
    if (x < 420u)
        return 0;
    if (y < 62u)
        return 1;
    if (y >= 64u && y < 124u)
        return 2;
    if (y >= 126u && y < 174u)
        return 3;
    if (y >= 224u)
        return 4;
    return 0;
}
