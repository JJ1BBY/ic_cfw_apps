/* SPDX-License-Identifier: MIT */
/* METEOR: the band and DETAIL, drawn with the SDK's shapes and its 5 x 7
 * letters (12 pixels a character at twice the size, 6 at once). The same
 * build-up as the ACARS RX List's band (a part a call, only what changed).
 * Integers only (ui.tick). Colours */
#include "ic705.h"
#include "ic705_radio.h"
#include "ic705_ui.h"
#include "ui.h"

enum { D_FRAME = 1u, D_ROW0 = 2u, D_BOTTOM = 2u << UI_ROWS, D_SKY = 4u << UI_ROWS, D_PING = 8u << UI_ROWS,
       D_ALL = (16u << UI_ROWS) - 1u };

static uint32_t ok, shown, dirty, epoch, seen_gen = 0xFFFFFFFFu, seen_page = 0xFFu, seen_echo = 0xFFFFFFFFu;
static void freq_list(const struct ui_echo *e);
static void echo_panel(const struct ui_echo *e);
volatile uint32_t meteor_draws;             /* parts drawn (the tests read it) */

void ui_open(void)
{
    ok = (uint32_t)ic_overlay_open(0, IC_SCREEN_H);
    ic_log_u32("meteor.colours", ok ? (uint32_t)ic_gfx_colors() : 0u);
}

static void num_right(uint32_t x_end, uint32_t y, int v, uint32_t ink)
{
    char b[6];
    uint32_t p = 5, neg = v < 0, u = (uint32_t)(neg ? -v : v);
    b[5] = 0;
    do {
        b[--p] = (char)('0' + u % 10u);
        u /= 10u;
    } while (u && p > 1u);
    if (neg)
        b[--p] = '-';
    ic_gfx_text(x_end - ic_gfx_text_width(b + p, 2), y, b + p, 2, ink);
}

static void frame(void)
{
    ic_gfx_fill(0, UI_TOP, IC_SCREEN_W, UI_H, IC_COL_BG);
    ic_gfx_fill(0, UI_TOP, IC_SCREEN_W, 1, IC_COL_FRAME);
    ic_gfx_fill(121, UI_TOP + 1u, 1, UI_H - 1u, IC_COL_FRAME);
    ic_gfx_text(UI_DATE_X, UI_HEAD_Y, "PEAK (LOCAL)", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(UI_CODE_X, UI_HEAD_Y, "SHOWER", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(UI_STR_X + 36u - 18u, UI_HEAD_Y, "STR", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(UI_ALT_X + 36u - 18u, UI_HEAD_Y, "ALT", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(UI_DN_X - 3u, UI_HEAD_Y, "D/N", 1, IC_COL_TEXT_SUB);
}

/* the sky: the horizon as the circle, the zenith in the middle, north up; the
 * chosen shower's radiant and the Sun (a ring on the rim when below it) */
static void sky(const struct ui_view *v, const struct ui_echo *e)
{
    if (v->sky_now == 2u) {
        echo_panel(e);
        return;
    }
    ic_gfx_fill(0, UI_TOP + 1u, 121, UI_H - 1u, IC_COL_BG);
    ic_gfx_circle(UI_SKY_CX, UI_SKY_CY, UI_SKY_R, IC_COL_METER_SCALE, 0);
    ic_gfx_circle(UI_SKY_CX, UI_SKY_CY, UI_SKY_R * 2 / 3, IC_COL_FRAME, 0);    /* altitude 30 */
    ic_gfx_circle(UI_SKY_CX, UI_SKY_CY, UI_SKY_R / 3, IC_COL_FRAME, 0);        /* 60 */
    ic_gfx_text(57, 154, "N", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(57, 262, "S", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(1, 208, "W", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(113, 208, "E", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(1, UI_HEAD_Y, v->sky_now ? "NOW" : "PEAK", 1, IC_COL_TEXT);
    if (!v->gps_ok)
        ic_gfx_text(85, UI_HEAD_Y, "NOGPS", 1, IC_COL_WARN);
    else if (v->gps_ok == 2u)               /* typed into the radio */
        ic_gfx_text(85, UI_HEAD_Y, "MYPOS", 1, IC_COL_TEXT_SUB);
    if (v->status != UI_OK || !v->n)
        return;
    if (v->sun_up)
        ic_gfx_circle(v->sun_x, v->sun_y, 4, IC_COL_ORANGE, 1);
    else                                    /* below the horizon: a ring on the rim */
        ic_gfx_circle(v->sun_x, v->sun_y, 4, IC_COL_ORANGE, 0);
    /* the radiant's azimuth and altitude as numbers, in the two lower corners */
    {
        char b[8] = "AZ ", c[8] = "ALT ";
        uint32_t k = 3;
        int az = v->rad_az;
        if (az >= 100)
            b[k++] = (char)('0' + az / 100);
        if (az >= 10)
            b[k++] = (char)('0' + az / 10 % 10);
        b[k++] = (char)('0' + az % 10);
        b[k] = 0;
        ic_gfx_text(1, 264, b, 1, IC_COL_SELECT);
        k = 4;
        int al = v->rad_alt;
        if (al < 0) {
            c[k++] = '-';
            al = -al;
        }
        if (al >= 10)
            c[k++] = (char)('0' + al / 10);
        c[k++] = (char)('0' + al % 10);
        c[k] = 0;
        ic_gfx_text(119u - ic_gfx_text_width(c, 1), 264, c, 1, IC_COL_SELECT);
    }
    if (v->rad_up) {
        ic_gfx_fill((uint32_t)(v->rad_x - 2), (uint32_t)(v->rad_y - 2), 5, 5, IC_COL_SELECT);
        int lx = v->rad_x + 5, ly = v->rad_y - 3;
        if (lx > 119 - 18)
            lx = v->rad_x - 5 - 18;
        if (ly < (int)UI_TOP + 2)
            ly = (int)UI_TOP + 2;
        ic_gfx_text((uint32_t)lx, (uint32_t)ly, v->rad_code, 1, IC_COL_SELECT);
    } else {                                /* below the horizon: a ring on the rim */
        ic_gfx_circle(v->rad_x, v->rad_y, 4, IC_COL_SELECT, 0);
        ic_gfx_circle(v->rad_x, v->rad_y, 3, IC_COL_SELECT, 0);
    }
}

static void put_u(char *b, uint32_t v)
{
    char t[11];
    uint32_t n = 0;
    do {
        t[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    while (n)
        *b++ = t[--n];
    *b = 0;
}

/* the echo counter's page of the chart: this hour's echoes (large), these 10
 * minutes', the level now against the threshold, and the last 24 hours */
static void echo_panel(const struct ui_echo *e)
{
    char b[24];
    ic_gfx_fill(0, UI_TOP + 1u, 121, UI_H - 1u, IC_COL_BG);
    ic_gfx_text(1, UI_HEAD_Y, "ECHO", 1, IC_COL_TEXT);
    ic_gfx_text(96, UI_HEAD_Y, "LIST", 1, IC_COL_SELECT);
    /* the entry in use (touch the top of the page: the list) */
    if (e->n_freqs)
        ic_gfx_text(1, 164, e->name[e->active], 1, IC_COL_SELECT);
    ic_gfx_fill(0, 174, 120, 1, IC_COL_FRAME);
    if (e->state == UI_ECHO_OFF) {
        ic_gfx_text(10, 210, "ECHO OFF", 2, IC_COL_TEXT_SUB);
        return;
    }
    if (e->state == UI_ECHO_TUNE && !e->n_freqs) {
        ic_gfx_text(4, 184, "NO LIST", 2, IC_COL_WARN);
        ic_gfx_text(4, 208, "WRITE ON THE CARD", 1, IC_COL_TEXT_SUB);
        ic_gfx_text(4, 218, "METEOR\\FREQS.TXT", 1, IC_COL_TEXT_SUB);
        return;
    }
    if (e->state == UI_ECHO_TUNE) {
        ic_gfx_text(4, 184, "NOT ON", 2, IC_COL_WARN);
        put_u(b, e->dial_khz / 1000u);
        uint32_t k = 0;
        while (b[k])
            k++;
        b[k++] = '.';
        b[k++] = (char)('0' + e->dial_khz / 100u % 10u);
        b[k++] = (char)('0' + e->dial_khz / 10u % 10u);
        b[k++] = (char)('0' + e->dial_khz % 10u);
        b[k] = 0;
        ic_gfx_text(4, 204, b, 2, IC_COL_WARN);
        ic_gfx_text(4, 228, "TOUCH THE NAME", 1, IC_COL_TEXT_SUB);
        ic_gfx_text(4, 238, "TO CHOOSE AND TUNE", 1, IC_COL_TEXT_SUB);
        if (e->tune_r < 0 && e->tune_r != 1)
            ic_gfx_text(4, 252, e->tune_r == -2 ? "TX: NOT TUNED" : "RADIO REFUSED", 1, IC_COL_WARN);
        return;
    }
    put_u(b, e->hour);
    ic_gfx_text(4, 178, b, 3, IC_COL_TEXT);
    ic_gfx_text(4, 202, "THIS HOUR", 1, IC_COL_TEXT_SUB);
    char t[16] = "10MIN ";
    put_u(t + 6, e->ten);
    ic_gfx_text(64, 180, t, 1, IC_COL_TEXT_SUB);
    char a[16] = "ALL ";
    put_u(a + 4, e->total);
    ic_gfx_text(64, 190, a, 1, IC_COL_TEXT_SUB);
    /* the level: 0..30 dB over 112 pixels */
    int lv = e->level_db < 0 ? 0 : e->level_db > 30 ? 30 : e->level_db;
    ic_gfx_fill(4, 212, 112, 4, IC_COL_FRAME);
    ic_gfx_fill(4, 212, (uint32_t)(112 * lv / 30), 4, e->ping ? IC_COL_TEAL : IC_COL_TEXT_SUB);
    /* the last 24 hours: 24 bars of 4 pixels with a gap of 1 */
    uint32_t mx = 1;
    for (uint32_t i = 0; i < 24u; i++)
        if (e->hist[i] > mx)
            mx = e->hist[i];
    for (uint32_t i = 0; i < 24u; i++) {
        const uint32_t h = 40u * e->hist[i] / mx;
        if (h)
            ic_gfx_fill(1u + 5u * i, 262u - h, 4, h, i == 23u ? IC_COL_SELECT : IC_COL_TEXT_SUB);
    }
    ic_gfx_fill(0, 263, 120, 1, IC_COL_FRAME);
    put_u(b, mx);
    ic_gfx_text(119u - ic_gfx_text_width(b, 1), 220, b, 1, IC_COL_TEXT_SUB);
    ic_gfx_text(1, 264, "24H", 1, IC_COL_TEXT_SUB);
}

/* the frequency list: the radio's full-screen list (4 rows a page); the one
 * in use is the cursor row; touching a row tunes the radio to it */
static void freq_list(const struct ui_echo *e)
{
    char pg[8];
    const uint32_t pages = (e->n_freqs + UI_LIST_ROWS - 1u) / UI_LIST_ROWS;
    const uint32_t page = e->list_top / UI_LIST_ROWS;
    pg[0] = (char)('0' + (page + 1u) % 10u);
    pg[1] = '/';
    pg[2] = (char)('0' + pages % 10u);
    pg[3] = 0;
    ic_ui_panel();
    ic_ui_title("ECHO FREQUENCY", pages > 1u ? pg : 0);
    for (uint32_t r = 0; r < UI_LIST_ROWS; r++) {
        const uint32_t i = e->list_top + r;
        if (i < e->n_freqs)
            ic_ui_list_row(r, e->name[i], e->value[i], i == e->active ? 1 : 0);
    }
    if (!e->n_freqs) {
        ic_gfx_text(12, 60, "NO FREQUENCY FOR THIS RADIO", 2, IC_COL_WARN);
        ic_gfx_text(12, 90, "WRITE ONE A LINE IN THE FILE", 2, IC_COL_TEXT);
        ic_gfx_text(ic_gfx_text(12, 114, ic_model_name(), 2, IC_COL_TEXT), 114, "\\METEOR\\FREQS.TXT", 2, IC_COL_TEXT);
        ic_gfx_text(12, 150, "NAME,MHZ,USB,WIDE (MSK144)", 2, IC_COL_TEXT_SUB);
        ic_gfx_text(12, 174, "NAME,MHZ,USB,TONE,1000,10", 2, IC_COL_TEXT_SUB);
    }
    ic_ui_side_buttons(page > 0u ? 1 : 0, page + 1u < pages ? 1 : 0, 1);
}

/* PING at the right of the heading for a second after an echo (any page of the chart) */
static void ping_mark(const struct ui_echo *e)
{
    ic_gfx_fill(420, UI_TOP + 1u, 48, 10, IC_COL_BG);
    if (e->state == UI_ECHO_COUNTING && e->ping) {
        ic_gfx_circle(424, UI_HEAD_Y + 3, 3, IC_COL_TEAL, 1);
        ic_gfx_text(430, UI_HEAD_Y, "PING", 1, IC_COL_TEAL);
    }
}

static void row(const struct ui_view *v, uint32_t i)
{
    const uint32_t y = UI_ROW_Y + UI_ROW_H * i;
    const struct ui_row *r = &v->row[i];
    const int sel = v->top + i == v->cursor;
    ic_gfx_fill(UI_LIST_X, y, UI_SCROLL_X - 2u - UI_LIST_X, UI_ROW_H, sel && r->used ? IC_COL_SELECT : IC_COL_BG);
    if (i == 0 && v->status != UI_OK) {
        const char *m = v->status == UI_NO_FILE ? "NO SHOWER DATA" : v->status == UI_BAD_FILE ? "BAD SHOWER DATA"
                        : v->status == UI_NO_MEMORY ? "NO MEMORY" : "LOADING";
        ic_gfx_text(UI_DATE_X, y + 1u, m, 2, v->status == UI_LOADING ? IC_COL_TEXT_SUB : IC_COL_WARN);
        if (v->status == UI_NO_FILE)
            ic_gfx_text(ic_gfx_text(UI_DATE_X, y + 18u, ic_model_name(), 1, IC_COL_TEXT_SUB), y + 18u,
                        "\\METEOR\\SHOWERS.BIN", 1, IC_COL_TEXT_SUB);
    }
    if (r->used && v->status == UI_OK) {
        const uint32_t ink = sel ? IC_COL_TEXT_ON_LIGHT : r->past ? IC_COL_TEXT_SUB : IC_COL_TEXT;
        ic_gfx_text(UI_DATE_X, y + 1u, r->date, 2, ink);
        ic_gfx_text(UI_CODE_X, y + 1u, r->code, 2, ink);
        ic_gfx_text(UI_STR_X + 36u - ic_gfx_text_width(r->str, 2), y + 1u, r->str, 2, ink);
        num_right(UI_ALT_X + 36u, y + 1u, r->alt, ink);
        char dn[2] = { r->dn, 0 };
        ic_gfx_text(UI_DN_X, y + 1u, dn, 2, ink);
        if (r->active)
            ic_gfx_circle((int)UI_ACT_X + 3, (int)y + 8, 3, sel ? IC_COL_TEXT_ON_LIGHT : IC_COL_TEAL, 1);
    }
    /* the scroll mark: this row's part of it */
    ic_gfx_fill(UI_SCROLL_X, y, 6, UI_ROW_H, IC_COL_BG);
    if (v->n > UI_ROWS) {
        const uint32_t all = UI_ROW_H * UI_ROWS;
        uint32_t a = UI_ROW_Y + all * v->top / v->n, b = UI_ROW_Y + all * (v->top + UI_ROWS) / v->n;
        if (b <= a)
            b = a + 1u;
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

static void bottom(const struct ui_view *v)
{
    const int any = v->status == UI_OK && v->n;
    ic_gfx_fill(UI_LIST_X, UI_ROW_Y + UI_ROW_H * UI_ROWS, IC_SCREEN_W - UI_LIST_X,
                UI_TOP + UI_H - (UI_ROW_Y + UI_ROW_H * UI_ROWS), IC_COL_BG);
    ic_ui_button(UI_DETAIL_X, UI_BOT_Y, UI_DETAIL_W, UI_BOT_H, IC_BTN_DARK, any ? IC_STATE_NORMAL : IC_STATE_OFF, 0, 0);
    ic_gfx_text(UI_DETAIL_X + 9u, UI_BOT_Y + 5u, "DETAIL", 2, any ? IC_COL_TEXT : IC_COL_TEXT_OFF);
    if (any)
        ic_gfx_text(UI_INFO_X, UI_BOT_Y + 5u, v->info, 2, IC_COL_TEXT);
    arrow(UI_UP_X, 1, any && v->cursor > 0);
    arrow(UI_DOWN_X, 0, any && v->cursor + 1u < v->n);
}

/* DETAIL: five lines, the day's graph (the radiant's altitude through the
 * local day of the peak; the Sun's day shaded), the sources */
static void detail(const struct ui_view *v)
{
    ic_ui_panel();
    ic_gfx_fill(0, 0, IC_SCREEN_W, 24, IC_COL_TITLE_BG);
    ic_gfx_fill(0, 23, IC_SCREEN_W, 1, IC_COL_FRAME);
    ic_gfx_text(205, 5, "DETAIL", 2, IC_COL_TEXT);
    if (v->status != UI_OK || !v->n) {
        ic_ui_side_buttons(0, 0, 1);
        return;
    }
    for (uint32_t i = 0; i < 6u; i++)
        ic_gfx_text(4, 26u + 18u * i, v->line[i], 2, i == 0u ? IC_COL_SELECT : i == 5u ? 0xFF40C8C8u : IC_COL_TEXT);
    const int x0 = UI_GRAPH_X, y0 = UI_GRAPH_Y, w = UI_GRAPH_W, h = UI_GRAPH_H;
    /* the day (Sun up) and the twilight as bands */
    for (uint32_t i = 0; i + 1u < UI_CURVE; i++) {
        const int s = (v->sun_curve[i] + v->sun_curve[i + 1]) / 2;
        const uint32_t c = s > 0 ? IC_COL_TEAL_EDGE : s > -18 ? 0xFF1C2A30u : IC_COL_BG;
        ic_gfx_fill((uint32_t)(x0 + w * (int)i / 48), (uint32_t)y0, (uint32_t)(w / 48 + 1), (uint32_t)h, c);
    }
    ic_gfx_frame((uint32_t)x0, (uint32_t)y0, (uint32_t)w, (uint32_t)h + 1u, 0, IC_COL_FRAME);
    for (int a = 30; a < 90; a += 30)
        ic_gfx_fill((uint32_t)x0, (uint32_t)(y0 + h - h * a / 90), (uint32_t)w, 1, IC_COL_FRAME);
    for (int hr = 6; hr < 24; hr += 6)
        ic_gfx_fill((uint32_t)(x0 + w * hr / 24), (uint32_t)y0, 1, (uint32_t)h, IC_COL_FRAME);
    if (v->peak_x >= 0)
        ic_gfx_fill((uint32_t)(x0 + v->peak_x), (uint32_t)y0, 2, (uint32_t)h, IC_COL_ORANGE);
    if (v->now_x >= 0)
        ic_gfx_fill((uint32_t)(x0 + v->now_x), (uint32_t)y0, 1, (uint32_t)h, IC_COL_TEXT);
    /* the radiant's altitude, above the horizon only */
    for (uint32_t i = 0; i + 1u < UI_CURVE; i++) {
        const int a0 = v->alt_curve[i], a1 = v->alt_curve[i + 1];
        if (a0 < 0 && a1 < 0)
            continue;
        const int c0 = a0 < 0 ? 0 : a0, c1 = a1 < 0 ? 0 : a1;
        ic_gfx_line(x0 + w * (int)i / 48, y0 + h - h * c0 / 90, x0 + w * (int)(i + 1u) / 48, y0 + h - h * c1 / 90, IC_COL_SELECT);
        ic_gfx_line(x0 + w * (int)i / 48, y0 + h - h * c0 / 90 + 1, x0 + w * (int)(i + 1u) / 48, y0 + h - h * c1 / 90 + 1, IC_COL_SELECT);
    }
    ic_gfx_text(1, (uint32_t)(y0 + h + 3), "0", 1, IC_COL_TEXT_SUB);
    ic_gfx_text((uint32_t)(x0 + w / 4 - 3), (uint32_t)(y0 + h + 3), "6", 1, IC_COL_TEXT_SUB);
    ic_gfx_text((uint32_t)(x0 + w / 2 - 6), (uint32_t)(y0 + h + 3), "12", 1, IC_COL_TEXT_SUB);
    ic_gfx_text((uint32_t)(x0 + 3 * w / 4 - 6), (uint32_t)(y0 + h + 3), "18", 1, IC_COL_TEXT_SUB);
    ic_gfx_text((uint32_t)(x0 + w - 12), (uint32_t)(y0 + h + 3), "24", 1, IC_COL_TEXT_SUB);
    ic_gfx_text((uint32_t)(x0 + w - 2) - ic_gfx_text_width(v->day, 1), (uint32_t)(y0 + 3), v->day, 1, IC_COL_TEXT);
    ic_gfx_text((uint32_t)(x0 + 8), (uint32_t)(y0 + 3), "ALT 90", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(4, 252, "DATA: IAU MDC, NASA MEO REPORT 13 (RADAR SCALE)", 1, IC_COL_TEXT_SUB);
    ic_gfx_text(4, 262, "TIMES AND ALTITUDES: THIS MODULE'S OWN CALCULATION", 1, IC_COL_TEXT_SUB);
    ic_ui_side_buttons(v->cursor > 0 ? 1 : 0, v->cursor + 1u < v->n ? 1 : 0, 1);
}

void ui_draw(const struct ui_view *v, const struct ui_echo *e, int running, uint32_t page, uint32_t hidden)
{
    if (!ok || ic_launcher_open())
        return;
    if (ic_launcher_epoch() != epoch) {     /* the launcher's list was over us */
        epoch = ic_launcher_epoch();
        dirty = D_ALL;
        seen_page = 0xFFu;
    }
    if (!running || (hidden && !page)) {
        if (shown) {
            ic_overlay_show(0);
            shown = 0;
        }
        dirty = D_ALL;
        seen_page = 0xFFu;
        return;
    }
    if (page == 2u) {
        if (seen_page != 2u || e->gen != seen_echo) {
            seen_page = 2u;
            seen_echo = e->gen;
            freq_list(e);
            ic_overlay_window(0, IC_SCREEN_H);
            ic_overlay_show(1);
            shown = 1;
            meteor_draws++;
        }
        dirty = D_ALL;
        return;
    }
    if (page) {
        if (seen_page != 1u || v->gen != seen_gen) {
            seen_page = 1u;
            seen_gen = v->gen;
            detail(v);
            ic_overlay_window(0, IC_SCREEN_H);
            ic_overlay_show(1);
            shown = 1;
            meteor_draws++;
        }
        dirty = D_ALL;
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
    if (v->gen != seen_gen) {
        seen_gen = v->gen;
        dirty |= D_ALL & ~D_FRAME;
    }
    if (e->gen != seen_echo) {
        seen_echo = e->gen;
        dirty |= D_PING | (v->sky_now == 2u ? D_SKY : 0u);
    }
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
    } else if (dirty & D_PING) {
        ping_mark(e);
        dirty &= ~D_PING;
    } else if (dirty & D_SKY) {
        sky(v, e);
        dirty &= ~D_SKY;
    } else if (dirty & D_BOTTOM) {
        bottom(v);
        dirty &= ~D_BOTTOM;
    } else {
        for (uint32_t i = 0; i < UI_ROWS; i++)
            if (dirty & (D_ROW0 << i)) {
                row(v, i);
                dirty &= ~(D_ROW0 << i);
                break;
            }
    }
    meteor_draws++;
}

int ui_hit(uint32_t x, uint32_t y, uint32_t *row_out, uint32_t echo_page)
{
    if (y < UI_TOP)
        return UI_HIT_NONE;
    if (x < 120u)
        return echo_page && y < 176u ? UI_HIT_ECHO_NAME : UI_HIT_SKY;
    if (x >= UI_LIST_X && y >= UI_ROW_Y && y < UI_ROW_Y + UI_ROW_H * UI_ROWS && x < UI_SCROLL_X - 2u) {
        *row_out = (y - UI_ROW_Y) / UI_ROW_H;
        return UI_HIT_ROW;
    }
    if (y >= UI_BOT_Y - 2u) {
        if (x >= UI_DETAIL_X && x < UI_DETAIL_X + UI_DETAIL_W)
            return UI_HIT_DETAIL;
        if (x >= UI_UP_X - 2u && x < UI_UP_X + UI_ARROW_W + 2u)
            return UI_HIT_UP;
        if (x >= UI_DOWN_X - 2u && x < IC_SCREEN_W)
            return UI_HIT_DOWN;
    }
    return UI_HIT_NONE;
}

int ui_list_row(uint32_t x, uint32_t y)
{
    if (x >= 413u || y < 24u || y >= 24u + 62u * UI_LIST_ROWS)
        return -1;
    return (int)((y - 24u) / 62u);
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
