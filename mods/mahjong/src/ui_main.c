/* SPDX-License-Identifier: MIT */
/* M4: the mahjong module. You (seat 0) against three CPU players (mj_cpu.c), on the full-screen
 * colour layer. A worker thread plays the game, reads the SD files and draws; the hooks only queue
 * input. Text is ASCII (the SDK's 5x7 letters). */
#include <stdint.h>
#include <string.h>
#include "ic705.h"
#include "ic705_ui.h"
#include "mj.h"
#include "mj_net.h"
#include "mj_ft4t.h"
#include "mj_ui.h"
#include "mj_chat.h"
#include "mj_air.h"
#include "mj_auto.h"

#define HUMAN hu                         /* your seat: 0 alone, the table's seat over the air */
static int hu;
#define TILES_PATH "C:\\IC-705\\MJTILES.BIN"
#define SAVE_PATH "C:\\IC-705\\MJSAVE.BIN"
#define HISC_PATH "C:\\IC-705\\MJHISC.BIN"

/* read by the emulator tests (test_mahjong.py) */
volatile uint32_t mj_ui_on, mj_screen, mj_waiting, mj_prompt_n, mj_hands, mj_games_done, mj_tiles_ok, mj_draws;
volatile uint32_t mj_cpu_ms = 250;       /* pause after a CPU action (the tests set 0) */
volatile int32_t mj_last_result[4];
volatile uint32_t mj_test_top;
volatile uint32_t mj_focus_xy, mj_pass_xy;  /* tests: where the focused tile and PASS are (x << 16 | y) */
volatile uint32_t mj_half;
volatile uint32_t mj_ntiles;              /* tests: tiles drawn so far (how much a redraw costs) */
/* tests: with mj_rec set, every tile, text and button of a full redraw is recorded (x, y, w, h) */
volatile uint32_t mj_rec, mj_nrects, mj_redraw, mj_force_screen;
volatile uint32_t mj_prompt_on;
volatile uint32_t mj_actions;            /* tests: actions the player has made (discards, calls, PASS) */          /* tests: the call prompt (or the choice of kan) is open */
volatile int16_t mj_rects[400][4];               /* 1: the half-screen mode (rows HALF_TOP..271) is in use */
volatile uint32_t mj_test_long;          /* tests: every river full (24) with 4 calls, points 100,000 */           /* tests: draw the longest top line (SOUTH 4 HONBA 10 STICK 5, 5 dora, LEFT 70) */

enum { SC_NONE, SC_MENU, SC_GAME, SC_RESULT, SC_FINAL, SC_RULES, SC_SCORES, SC_NET };

/* the half-screen mode: the radio draws its top bar, frequency and S/Po meter in rows 1..145 of
 * its main screen (measured on the emulator's stock screen); the game
 * uses rows 146..271 there */
#define HALF_TOP 146
#define HALF_H (272 - HALF_TOP)

#define KANA_N 89                        /* 63 of JIS X 0201 + 26 voiced kana in one cell */
#define KS_H 9                           /* katakana 6 x 9 (scale 1, 7 apart) and 10 x 15 (scale 2, 12 apart) */
#define KL_H 15
static const uint8_t *kana_s, *kana_l;

/* ---- state ---- */
mj_game mj_g;                            /* the game (global: the emulator test compares it) */
#define g mj_g
static mj_view view;
static mj_action acts[64];
static int nacts;
static uint8_t *tiles;                   /* MJTILES.BIN (heap) */
static uint32_t pal[16];
static volatile uint32_t evq[16], ev_head, ev_tail;
static volatile uint32_t ready, want_open, want_close, open_req, started, release_sent;
static uint32_t touching, key_prev;
static int screen, full, menu_sel, rules_sel, has_save, colours;
static int focus, riichi_sel, prompt, prompt_focus, prompt_kan;
static int half;                         /* the player's choice: half-screen mode (setting "half") */
static volatile uint32_t touch_grab, grab_on, want_toggle;
static mj_action popt[9];
static int npopt;
static char msg[24];
static uint32_t msg_ver, epoch, seq;

static mj_game scratch;                  /* a saved game (checked at start); the last hand's result over the air */

/* ---- the table over the air (mj_net.c, ui_dvport.c) ---- */
void mj_dvport_link(mjn_link *l);
int mj_dvport_ready(void);               /* 1: lines can be sent */
void mj_dvport_log(void);
void mj_dvport_tick(void);               /* ui.tick: the line to send to the radio's DV data TX */
int mj_dvport_err(void);                 /* the radio's last refusal (IC_TX_E_*), 0 = none */
void mj_ft4_work(void);
/* the FT4 table (ui_ft4.c): the same seven calls as MJNET's */
extern volatile uint32_t mjft4;
void ft4_net_init(mjn *n, int role, const mjn_link *lk, mj_game *g, const mj_rules *r, const char *call,
                  const uint8_t *rnd16, int opts, mjn_event_fn ev, void *ctx);
void ft4_net_poll(mjn *n);
int ft4_net_need_choice(mjn *n, mj_action *acts, int max, uint32_t *ms_left, uint16_t *id);
int ft4_net_choose(mjn *n, const mj_action *a);
int ft4_net_start_now(mjn *n);
int ft4_net_new_table(mjn *n);
int ft4_net_waiting_for(const mjn *n);
void ft4_net_stop(void);
int ft4_net_bye(void);
int ft4_net_bye_done(void);
int ft4_net_hold(void);
void ft4_net_go(int again);
int ft4_net_other(uint16_t *table, const char **call);
int ft4_net_region(void);
int ft4_net_tables(uint16_t table[4], const char *call[4], uint8_t region[4]);
void ft4_net_pick(int i);
uint32_t ft4_net_sig(void);
volatile uint8_t mj_net_bye;             /* FT4: 1 = sending my call sign before leaving; 2 = leave without it (tests read it) */
#define net_bye mj_net_bye
void mj_ft4_tick(void);
void mj_fmport_work(int on);             /* worker: the FM path on / off, frames received -> lines */
extern volatile uint32_t mjfm;
extern char mjfm_call[];
static uint32_t log_at;
static mjn net;
/* the table's code is the part MJNET.ICP: read by net_start, taken out
 * by net_leave; these are its functions while it is in (0 otherwise) */
static struct {
    void (*init)(mjn *, int, const mjn_link *, mj_game *, const mj_rules *, const char *, const uint8_t *,
                 int, mjn_event_fn, void *);
    void (*poll)(mjn *);
    int (*need_choice)(mjn *, mj_action *, int, uint32_t *, uint16_t *);
    int (*choose)(mjn *, const mj_action *);
    int (*start_now)(mjn *);
    int (*new_table)(mjn *);
    int (*waiting_for)(const mjn *);
} np;
mjcu *mj_chat;                           /* the chat of a DV or FM table (mj_chat.h), 0: none; in the part, as np */
volatile int32_t mj_part_err;              /* ic_part_load's last refusal (the screen, tests) */
volatile uint32_t mj_heap_left;            /* ic_alloc_left() after the part was read (tests, notes) */
static int net_sel, net_wait = -2, net_sig, net_err, two_was;
static int net_menu;                     /* the table's menu opened from the game (EXIT) */
static uint32_t res_at;
volatile uint32_t mj_net_state, mj_net_seat, mj_hd_no, mj_hd_n;   /* tests */
volatile uint8_t mj_hd[32];              /* tests: the digest of the last hand that ended */
static void draw_net(void);
static void net_start(int role);
static void net_leave(void);
static void net_tick(void);

typedef struct { int32_t score, points; uint8_t game, y, m, d; } hiscore;
static hiscore hs[10];
static int nhs;

/* The resident part keeps memcpy only when its own code uses it; the compiler calls memcpy for
 * struct copies. A weak one here is used only when the resident part has none. */
__attribute__((weak)) void *memcpy(void *d, const void *s, size_t n)
{
    uint8_t *a = (uint8_t *)d;
    const uint8_t *b = (const uint8_t *)s;
    while (n--) *a++ = *b++;
    return d;
}

/* ---- input (hooks: queue only) ---- */
static void push(uint32_t e)
{
    uint32_t h = ev_head;
    if (((h + 1u) & 15u) != ev_tail) { evq[h] = e; ev_head = (h + 1u) & 15u; }
}

static int pop(uint32_t *e)
{
    uint32_t t = ev_tail;
    if (t == ev_head) return 0;
    *e = evq[t];
    ev_tail = (t + 1u) & 15u;
    return 1;
}

static void worker(void *arg);

void on_tick(void)
{
    int d;
    if (!started) {
        started = 1;
        ic_log_u32("mj.thread", ic_thread_start(worker, 0, 12288));
    }
    d = ic_dial_delta(IC_DIAL_MULTI);
    if (want_open && ready) {
        want_open = 0;
        if (ic_overlay_open(0, 272)) {
            colours = ic_gfx_colors();
            ic_log_u32("mj.colors", (uint32_t)colours);
            release_sent = 0;
            mj_ui_on = 1;
            open_req = 1;
        } else ic_log("mj.no_overlay");
    }
    if (want_close) {
        want_close = 0;
        ic_overlay_show(0);
        ic_input_grab(0);
        grab_on = 0;
        mj_ui_on = 0;
        ic_log("mj.closed");
    }
    if (mj_ui_on) {
        /* hold the input: always in full mode; in half mode only while a finger is on the game's
         * rows (the radio keeps its keys, dials and the rest of the touch screen) */
        uint32_t want = !mj_half || touch_grab;
        if (grab_on && !ic_input_grabbed()) {        /* EXIT twice: the harness let go */
            grab_on = 0;
            if (!mj_half && !release_sent) { release_sent = 1; push((uint32_t)EV_EXIT << 24); }
        } else if (want && !grab_on) { ic_input_grab(1); grab_on = 1; }
        else if (!want && grab_on) { ic_input_grab(0); grab_on = 0; }
    }
    if (mj_ui_on && d && !mj_half) push((uint32_t)EV_TURN << 24 | (uint32_t)(d + 2048));
    mj_dvport_tick();
    mj_ft4_tick();                               /* the FT4 table's voice TX request (ui_ft4.c) */
}

uint32_t on_key(uint32_t k)
{
    uint32_t edge = k && k != key_prev;
    key_prev = k;
    if (!mj_ui_on || mj_half) return k;      /* half mode: every key is the radio's */
    if (edge && k == IC_KEY_MULTI) push((uint32_t)EV_PRESS << 24);
    if (edge && k == IC_KEY_EXIT) push((uint32_t)EV_EXIT << 24);
    if (edge && k == IC_KEY_MSCOPE) push((uint32_t)EV_MODE << 24);
    return 0;
}

void on_touch(void)
{
    uint32_t x, y;
    int t = ic_touch(&x, &y);
    int press = t && !touching;
    touching = (uint32_t)t;
    if (!t) touch_grab = 0;                     /* the finger is up: ui.tick lets the input go */
    if (!press || !mj_ui_on || ic_launcher_open()) return;
    if (mj_half) {
        if (y < HALF_TOP) return;                /* the radio's part of the screen */
        touch_grab = 1;                          /* the rest of this touch is the game's */
        if (!grab_on) { ic_input_grab(1); grab_on = 1; }
    }
    push((uint32_t)EV_TAP << 24 | (x & 0xFFFu) << 12 | (y & 0xFFFu));
}

/* the launcher's entry: open, or close when open. In half mode the keys are the radio's (EXIT
 * too), so the launcher is the way out there (on a radio 2026-12-21: chosen again, it did
 * nothing, and the game could be left only by FULL and EXIT) */
void on_launch(void)
{
    if (!mj_ui_on) want_open = 1;
    else push((uint32_t)EV_QUIT << 24);
}

void on_stop(void)
{
    ic_log("mj.stop_for_swap");
}

/* ---- text helpers ---- */
char *put_s(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
char *put_i(char *p, int32_t v, int plus)
{
    char b[12];
    int n = 0;
    uint32_t u;
    if (v < 0) { *p++ = '-'; u = (uint32_t)(-v); }
    else { if (plus) *p++ = '+'; u = (uint32_t)v; }
    do { b[n++] = (char)('0' + u % 10u); u /= 10u; } while (u);
    while (n) *p++ = b[--n];
    *p = 0;
    return p;
}
/* 27000 -> "27,000" */
static char *put_pts(char *p, int32_t v)
{
    char b[16];
    int n = 0, k = 0;
    uint32_t u = (uint32_t)(v < 0 ? -v : v);
    do {
        if (k && k % 3 == 0) b[n++] = ',';
        b[n++] = (char)('0' + u % 10u);
        u /= 10u;
        k++;
    } while (u);
    if (v < 0) *p++ = '-';
    while (n) *p++ = b[--n];
    *p = 0;
    return p;
}
/* +4200 -> "+4,200" */
static char *put_delta(char *p, int32_t v)
{
    if (v > 0) *p++ = '+';
    return put_pts(p, v);
}

/* +61200 -> "+61.2" */
static char *put_k(char *p, int32_t v)
{
    int32_t a = v < 0 ? -v : v;
    *p++ = v < 0 ? '-' : '+';
    p = put_i(p, a / 1000, 0);
    *p++ = '.';
    *p++ = (char)('0' + (a % 1000) / 100);
    *p = 0;
    return p;
}

/* the yaku in half-width katakana, in the order of MJ_Y_* (mj.h) */
static const char *const YAKU_KANA[MJ_Y_COUNT] = {
    "\330\260\301", "\262\257\312\337\302", "\322\335\276\336\335\302\323", "\313\337\335\314", "\262\260\315\337\260\272\260", "\300\335\324\265",
    "\312\270", "\312\302", "\301\255\335", "\274\336\266\276\336", "\312\336\266\276\336", "\312\262\303\262",
    "\316\263\303\262", "\330\335\274\254\335", "\301\254\335\266\335", "\300\336\314\336\331\330\260\301", "\301\260\304\262\302", "\273\335\274\256\270",
    "\262\257\302\260", "\301\254\335\300", "\304\262\304\262", "\273\335\261\335\272\263", "\273\335\274\256\270\304\336\263\272\263", "\273\335\266\335\302",
    "\274\256\263\273\335\271\336\335", "\316\335\333\263\304\263", "\330\254\335\315\337\260\272\260", "\316\335\262\302", "\274\336\255\335\301\254\335", "\301\335\262\302",
    "\272\270\274\321\277\263", "\272\270\27413\322\335", "\275\260\261\335\272\263", "\275\260\261\335\272\263\300\335\267", "\300\336\262\273\335\271\336\335", "\274\256\263\275\260\274\260",
    "\300\336\262\275\260\274\260", "\302\260\262\260\277\260", "\301\335\333\263\304\263", "\330\255\263\262\260\277\260", "\301\255\263\332\335", "\274\336\255\335\276\262\301\255\263\332\335",
    "\275\260\266\335\302", "\303\335\316\263", "\301\260\316\263", "\304\336\327", "\263\327\304\336\327", "\261\266\304\336\327"};
static const char *yaku_name(int y) { return y >= 0 && y < MJ_Y_COUNT ? YAKU_KANA[y] : "?"; }

static const char *const SEATNAME[4] = {"YOU", "\274\323\301\254", "\304\262\322\335", "\266\320\301\254"};
static int netmode;                      /* 0 alone, 1 a player at a table, 2 an onlooker */
/* an onlooker has no "you": the seats by their wind this hand */
static const char *const WINDNAME[4] = {"EAST", "SOUTH", "WEST", "NORTH"};
const char *seat_name(int s) { return netmode == 2 ? WINDNAME[(s - g.dealer) & 3] : SEATNAME[(s - HUMAN) & 3]; }

static void tile_text(int k, char *o)
{
    if (k < 27) { o[0] = (char)('1' + k % 9); o[1] = "mps"[k / 9]; o[2] = 0; }
    else { o[0] = "ESWNPFC"[k - 27]; o[1] = 0; }
}

static int differ(const void *a, const void *b, int n)
{
    const uint8_t *p = (const uint8_t *)a, *q = (const uint8_t *)b;
    while (n--) if (*p++ != *q++) return 1;
    return 0;
}

void rec(int x, int y, int w, int h)
{
    uint32_t n = mj_nrects;
    if (!mj_rec || n >= 400) return;
    mj_rects[n][0] = (int16_t)x; mj_rects[n][1] = (int16_t)y; mj_rects[n][2] = (int16_t)w; mj_rects[n][3] = (int16_t)h;
    mj_nrects = n + 1;
}
/* a kana followed by a voiced mark (0xDE, 0xDF) is one cell (the glyphs after the 63: ｳﾞ ｶﾞ..ｺﾞ
 * ｻﾞ..ｿﾞ ﾀﾞ..ﾄﾞ ﾊﾞ..ﾎﾞ, then ﾊﾟ..ﾎﾟ); -1 if the pair has none */
static int voiced(int b, int m)
{
    if (m == 0xDE) {
        if (b == 0xB3) return 63;
        if (b >= 0xB6 && b <= 0xC4) return 64 + b - 0xB6;
        if (b >= 0xCA && b <= 0xCE) return 79 + b - 0xCA;
    } else if (m == 0xDF && b >= 0xCA && b <= 0xCE) return 84 + b - 0xCA;
    return -1;
}

/* a letter is 6 * scale apart, a katakana 7 at scale 1 and 12 at scale 2; no gap after the last */
static int adv(int ch, int scale) { return ch >= 0x80 && scale == 1 ? 7 : 6 * scale; }
int text_w(const char *s, int scale)
{
    int w = 0;
    for (; *s; s++) {
        w += adv((uint8_t)*s, scale);
        if ((uint8_t)*s >= 0x80 && voiced((uint8_t)s[0], (uint8_t)s[1]) >= 0) s++;
    }
    return w ? w - scale : 0;
}

/* a half-width katakana glyph (0..62 = JIS X 0201 0xA1..0xDF, 63.. voiced): 6 x 9 at scale 1,
 * 10 x 15 at scale 2, drawn as runs */
static void kana(int x, int y, int gi, int scale, uint32_t col)
{
    int r, w = scale == 1 ? 6 : 10, h = scale == 1 ? KS_H : KL_H;
    if (gi < 0 || gi >= KANA_N || !kana_s) { fill(x, y + h / 2, w, 1, col); return; }   /* no font file: a dash */
    for (r = 0; r < h; r++) {
        uint32_t v = scale == 1 ? (uint32_t)kana_s[gi * KS_H + r] << 8
                                : (uint32_t)kana_l[gi * 2 * KL_H + 2 * r] << 8 | kana_l[gi * 2 * KL_H + 2 * r + 1];
        int cx = 0;
        while (cx < w) {
            int run = 0;
            while (cx + run < w && (v >> (15 - cx - run) & 1u)) run++;
            if (run) { fill(x + cx, y + r, run, 1, col); cx += run; }
            else cx++;
        }
    }
}

static int has_kana(const char *s) { while (*s) if ((uint8_t)*s++ >= 0x80) return 1; return 0; }

void raw_text(int x, int y, const char *s, int scale, uint32_t c)
{
    char buf[48];
    int n = 0;
    for (;; s++) {
        int ch = (uint8_t)*s;
        if (!ch || ch >= 0x80 || n == 47) {
            if (n) { buf[n] = 0; ic_gfx_text((uint32_t)x, (uint32_t)y, buf, scale, c); x += 6 * scale * n; n = 0; }
            if (!ch) break;
            if (ch >= 0x80) {
                int vi = voiced(ch, (uint8_t)s[1]);
                kana(x, y, vi >= 0 ? vi : ch - 0xA1, scale, c);
                if (vi >= 0) s++;
                x += adv(ch, scale);
                continue;
            }
        }
        buf[n++] = (char)ch;
    }
}

/* the glyphs' box: 5x7 letters (6x9 / 10x15 with katakana) */
void text(int x, int y, const char *s, int scale, uint32_t c)
{
    if (*s) rec(x, y, text_w(s, scale) - scale, has_kana(s) ? (scale == 1 ? KS_H : KL_H) : 7 * scale);
    raw_text(x, y, s, scale, c);
}
void fill(int x, int y, int w, int h, uint32_t c) { ic_gfx_fill((uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h, c); }
void frame2(int x, int y, int w, int h, uint32_t c)
{
    fill(x, y, w, 2, c); fill(x, y + h - 2, w, 2, c); fill(x, y, 2, h, c); fill(x + w - 2, y, 2, h, c);
}

/* ---- tiles ---- */
#define HW 29
#define HH 42
#define RW 14
#define RH 19
#define MW 21
#define MH 30
#define HAND_BYTES (15 * HH)
#define RIVER_BYTES (7 * RH)
#define MID_BYTES (11 * MH)
#define TILE_BYTES (37u * (HAND_BYTES + RIVER_BYTES + MID_BYTES))

static int tile_index(int id)
{
    int k = MJ_KIND(id);
    if (k == 4 && (id & 3) < g.rules.red[0]) return 34;
    if (k == 13 && (id & 3) < g.rules.red[1]) return 35;
    if (k == 22 && (id & 3) < g.rules.red[2]) return 36;
    return k;
}

/* id: a tile id; big: hand size. The picture is drawn as runs of one colour. */
static void draw_tile(int x, int y, int id, int big)
{
    int w = big == 1 ? HW : big == 2 ? MW : RW, h = big == 1 ? HH : big == 2 ? MH : RH, idx = tile_index(id);
    mj_ntiles++;
    rec(x, y, w, h);
    if (tiles && colours == 256) {
        int rb = (w + 1) / 2, r, c;
        const uint8_t *p = tiles + 80 + (big == 1 ? idx * HAND_BYTES : big == 2 ? 37 * (HAND_BYTES + RIVER_BYTES) + idx * MID_BYTES
                                                  : 37 * HAND_BYTES + idx * RIVER_BYTES);
        for (r = 0; r < h; r++, p += rb) {
            int x0 = 0, v0 = p[0] >> 4;
            for (c = 1; c <= w; c++) {
                int v = c < w ? ((c & 1) ? p[c >> 1] & 15 : p[c >> 1] >> 4) : -1;
                if (v != v0) { fill(x + x0, y + r, c - x0, 1, pal[v0]); x0 = c; v0 = v; }
            }
        }
        return;
    }
    {   /* no picture file: letters on an ivory face */
        char t[3];
        int k = MJ_KIND(id);
        uint32_t col = k < 9 ? 0xFFC82828u : k < 18 ? 0xFF1E5AB4u : k < 27 ? 0xFF1E823Cu : 0xFF191919u;
        fill(x, y, w, h, C_IVORY);
        tile_text(k, t);
        if (idx >= 34) col = 0xFFC82828u;
        raw_text(x + (big ? 3 : 1), y + (big == 1 ? 13 : big ? 8 : 6), t, big == 1 ? 2 : 1, col);
    }
}

static int load_tiles(void)
{
    static const uint32_t need = 80u + TILE_BYTES + KANA_N * (KS_H + 2u * KL_H);
    uint8_t head[80];
    int h = ic_file_open(TILES_PATH, 0), n, i;
    if (h < 0) return 0;
    n = ic_file_read(h, head, 80);
    if (n != 80 || differ(head, "MJT3", 4) || head[4] != 37 || head[5] != 37 || head[6] != HW || head[7] != HH ||
        head[8] != RW || head[9] != RH || head[10] != MW || head[11] != MH || head[12] != 37 || head[13] != KANA_N ||
        head[14] != KS_H || head[15] != KL_H) { ic_file_close(h); return 0; }
    if (!tiles) tiles = (uint8_t *)ic_alloc(need);
    if (!tiles) { ic_file_close(h); return 0; }
    memcpy(tiles, head, 80);
    n = ic_file_read(h, tiles + 80, need - 80u);
    ic_file_close(h);
    if (n != (int)(need - 80u)) return 0;
    kana_s = tiles + 80 + TILE_BYTES;
    kana_l = kana_s + KANA_N * KS_H;
    for (i = 0; i < 16; i++)
        pal[i] = (uint32_t)head[16 + 4 * i] | (uint32_t)head[17 + 4 * i] << 8 | (uint32_t)head[18 + 4 * i] << 16 |
                 (uint32_t)head[19 + 4 * i] << 24;
    return 1;
}

/* ---- SD: the game in progress, high scores ---- */
static uint8_t filebuf[8 + sizeof(mj_game)];

static void save_game(void)
{
    uint32_t head[2] = {0x31534A4Du, sizeof g};     /* "MJS1" */
    int h;
    ic_file_delete(SAVE_PATH);
    h = ic_file_open(SAVE_PATH, 1);
    if (h < 0) { ic_log_u32("mj.save_err", (uint32_t)-h); return; }
    memcpy(filebuf, head, 8);
    memcpy(filebuf + 8, &g, sizeof g);
    ic_file_write(h, filebuf, sizeof filebuf);
    ic_file_close(h);
    has_save = 1;
    ic_log("mj.saved");
}

static int load_game(mj_game *out)
{
    uint32_t head[2];
    int h = ic_file_open(SAVE_PATH, 0), ok = 0;
    if (h < 0) return 0;
    if (ic_file_read(h, head, 8) == 8 && head[0] == 0x31534A4Du && head[1] == sizeof(mj_game))
        ok = ic_file_read(h, out, sizeof(mj_game)) == (int)sizeof(mj_game);
    ic_file_close(h);
    return ok && out->phase <= MJ_PH_HAND_OVER;
}

static void load_hiscores(void)
{
    uint32_t head[2];
    int h = ic_file_open(HISC_PATH, 0);
    nhs = 0;
    if (h < 0) return;
    if (ic_file_read(h, head, 8) == 8 && head[0] == 0x31484A4Du && head[1] <= 10u &&
        ic_file_read(h, hs, head[1] * sizeof(hiscore)) == (int)(head[1] * sizeof(hiscore)))
        nhs = (int)head[1];
    ic_file_close(h);
}

static void save_hiscores(void)
{
    uint32_t head[2] = {0x31484A4Du, (uint32_t)nhs};
    int h;
    ic_file_delete(HISC_PATH);
    h = ic_file_open(HISC_PATH, 1);
    if (h < 0) return;
    memcpy(filebuf, head, 8);
    memcpy(filebuf + 8, hs, sizeof hs);
    ic_file_write(h, filebuf, 8u + (uint32_t)nhs * sizeof(hiscore));
    ic_file_close(h);
}

static void add_hiscore(int32_t score, int32_t points)
{
    struct ic_clock c;
    hiscore e;
    int i, j;
    memset(&e, 0, sizeof e);
    e.score = score;
    e.points = points;
    e.game = g.rules.east_only ? 0 : 1;
    ic_clock(&c);
    if (c.year >= 2020 && c.month) { e.y = (uint8_t)(c.year - 2000); e.m = c.month; e.d = c.day; }
    for (i = 0; i < nhs && hs[i].score >= score; i++) {}
    if (i >= 10) return;
    for (j = nhs < 10 ? nhs : 9; j > i; j--) hs[j] = hs[j - 1];
    hs[i] = e;
    if (nhs < 10) nhs++;
    save_hiscores();
}

/* ---- rules ---- */
static const char *const RULE_KEY[8] = {"kuitan", "aka", "atozuke", "atamahane", "kiriage", "tobi", "hanchan", "uma"};
static const char *const RULE_NAME[8] = {"\270\262\300\335", "\261\266\304\336\327", "\261\304\302\336\271", "\261\300\317\312\310", "\267\330\261\271\336\317\335\266\336\335", "\304\313\336", "\312\335\301\254\335", "\263\317 10-20"};

static void set_half(int on)
{
    half = on;
    ic_setting_set("half", on ? "true" : "false");
    ic_settings_save();
    ic_log_u32("mj.half", (uint32_t)on);
}

static void read_rules(mj_rules *rp)
{
#define r (*rp)
    mj_rules_default(&r);
    r.kuitan = (uint8_t)ic_setting_int("kuitan");
    r.red[0] = r.red[1] = r.red[2] = (uint8_t)(ic_setting_int("aka") ? 1 : 0);
    r.atozuke = ic_setting_int("atozuke") ? MJ_ATO_ARI : MJ_ATO_SAKI;
    r.head_bump = (uint8_t)ic_setting_int("atamahane");
    r.kiriage = (uint8_t)ic_setting_int("kiriage");
    r.bust_end = (uint8_t)ic_setting_int("tobi");
    r.east_only = (uint8_t)!ic_setting_int("hanchan");
    if (!ic_setting_int("uma")) memset(r.uma, 0, sizeof r.uma);
#undef r
}

static void new_game(void)
{
    mj_rules r;
    uint32_t seeds[4];
    struct ic_clock c;
    read_rules(&r);
    hu = 0;
    ic_clock(&c);
    seeds[0] = ic_tick_count();
    seeds[1] = (uint32_t)c.sec | (uint32_t)c.min << 8 | (uint32_t)c.hour << 16 | (uint32_t)c.day << 24;
    seeds[2] = ++seq;
    seeds[3] = (uint32_t)c.year << 8 | c.month;
    mj_game_init(&g, &r, seeds);
    ic_log("mj.new_game");
}

/* ---- the game screen: places ---- */
typedef struct { int16_t lx, ly, align, rx, ry, mx, my, mw, ax, ay, aw, ah, rp; } seatpos;
/* by place: 0 you, 1 shimocha (right), 2 toimen (top), 3 kamicha (left); rp = river tiles a row.
 * Every discard is shown: up to 27 (9 x 3) in the centre, 30 (6 x 5) at the sides. */
static const seatpos SP[4] = {
    {240, 116, 1, 173, 125, 0, 0, 0, 172, 114, 137, 72, 9},
    {476, 23, 2, 386, 44, 386, 148, 6, 380, 22, 100, 170, 6},
    {240, 23, 1, 173, 33, 312, 33, 3, 124, 32, 254, 82, 9},
    {4, 23, 0, 4, 44, 4, 148, 6, 0, 22, 110, 170, 6},
};

typedef struct {
    uint8_t nriver[4], ncalled[4], nmeld[4], riichi[4], live, honba, sticks, ndora, testtop;
    int32_t score[4];
    uint8_t hand[14], nhand, drawn, nbtn, rsel, prompt, waiting;
    int8_t focus;
    uint32_t msg_ver;
} snap;
static snap last;

/* the hand in screen order: sorted, the drawn tile last */
static int disp[14], ndisp, drawn_slot;
static int btn_type[4], nbtn;
/* after your riichi (mj_auto.h): the drawn tile goes by itself after AUTO_MS while the button says [AUTO: ON]; a touch
 * turns it off for this hand (or on again), and the next riichi has it on */
#define BT_AUTO_ON 0x40
#define BT_AUTO_OFF 0x41
#define AUTO_MS 700u
static mj_auto au;
volatile uint32_t mj_auto_n;             /* tiles discarded so (tests) */

static void take_snap(snap *s)
{
    int i, j;
    memset(s, 0, sizeof *s);
    for (i = 0; i < 4; i++) {
        s->nriver[i] = g.nriver[i];
        for (j = 0; j < g.nriver[i]; j++) s->ncalled[i] += (g.rflag[i][j] & MJ_RF_CALLED) ? 1 : 0;
        s->nmeld[i] = g.nmeld[i];
        s->riichi[i] = g.riichi[i];
        s->score[i] = g.score[i];
    }
    s->live = (uint8_t)mj_live_left(&g); s->honba = g.honba; s->sticks = g.sticks; s->ndora = g.ndora;
    s->testtop = (uint8_t)mj_test_top;
    memcpy(s->hand, g.hand[HUMAN], 14);
    s->nhand = g.nhand[HUMAN];
    s->drawn = (g.turn == HUMAN) ? g.drawn : MJ_NONE;
    s->rsel = (uint8_t)riichi_sel;
    s->prompt = (uint8_t)prompt;
    s->waiting = (uint8_t)mj_waiting;
    s->nbtn = (uint8_t)(nbtn | au.off << 4);
    s->focus = (int8_t)focus;
    s->msg_ver = msg_ver;
}

static void hand_order(void)
{
    int i, j, n = 0, d = (g.turn == HUMAN && g.phase == MJ_PH_TURN) ? g.drawn : MJ_NONE, dn = -1;
    for (i = 0; i < g.nhand[HUMAN]; i++) {
        int id = g.hand[HUMAN][i];
        if (id == d && dn < 0) { dn = id; continue; }
        for (j = n; j > 0 && disp[j - 1] > id; j--) disp[j] = disp[j - 1];
        disp[j] = id;
        n++;
    }
    drawn_slot = -1;
    if (dn >= 0) { drawn_slot = n; disp[n++] = dn; }
    ndisp = n;
}

static int half_view(void) { return half && (screen == SC_GAME || screen == SC_RESULT); }
static int slot_x(int i) { return half_view() ? 4 + i * 23 + (i == drawn_slot ? 5 : 0) : 4 + i * 31 + (i == drawn_slot ? 6 : 0); }
#define HAND_Y_HALF 240
static int slot_y(void) { return half_view() ? HAND_Y_HALF : 226; }
static int slot_w(void) { return half_view() ? MW : HW; }
static int slot_h(void) { return half_view() ? MH : HH; }

/* buttons of the turn: TSUMO, RIICHI, KAN, 9 KINDS (only the legal ones) */
static const char *btn_label(int t)
{
    return t == BT_AUTO_ON ? "AUTO: ON" : t == BT_AUTO_OFF ? "AUTO: OFF" : t == MJ_A_TSUMO ? "\302\323" : t == MJ_A_RIICHI ? "\330\260\301" : t == MJ_A_ANKAN ? "\266\335" : "\267\255\263\274\255";
}

static void make_buttons(void)
{
    int i, has[4] = {0, 0, 0, 0};
    nbtn = 0;
    for (i = 0; i < nacts && mj_waiting && g.phase == MJ_PH_TURN; i++) {
        if (acts[i].type == MJ_A_TSUMO) has[0] = 1;
        if (acts[i].type == MJ_A_RIICHI) has[1] = 1;
        if (acts[i].type == MJ_A_ANKAN || acts[i].type == MJ_A_KAKAN) has[2] = 1;
        if (acts[i].type == MJ_A_KYUSHU) has[3] = 1;
    }
    if (has[0]) btn_type[nbtn++] = MJ_A_TSUMO;
    if (has[1]) btn_type[nbtn++] = MJ_A_RIICHI;
    if (has[2]) btn_type[nbtn++] = MJ_A_ANKAN;
    if (has[3]) btn_type[nbtn++] = MJ_A_KYUSHU;
    if (!nbtn && netmode != 2 && g.riichi[HUMAN] && (g.phase == MJ_PH_TURN || g.phase == MJ_PH_CALL))
        btn_type[nbtn++] = au.off ? BT_AUTO_OFF : BT_AUTO_ON;    /* also while the others play */
}

#define BTN_Y 189
#define BTN_W 88
#define BTN_H 25
#define HAND_Y 226
static int btn_x(int i) { return 4 + i * 92; }
/* half mode: the buttons right of the hand (x 330..), 34 wide, 28 high */
#define HB_X 334
#define HB_W 34
#define HB_H 28
static int hbtn_x(int i) { return HB_X + i * (HB_W + 2); }
static int btn_wide(int t, int hv) { return t >= BT_AUTO_ON ? (hv ? 62 : 118) : hv ? HB_W : BTN_W; }    /* [AUTO: OFF] is alone */

void button(int x, int y, int w, int h, const char *s, int focused)
{
    int tw = text_w(s, 2);
    rec(x, y, w, h);
    ic_gfx_rrect((uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h, 4, C_BTN, C_BTN, C_BTN_EDGE);
    raw_text(x + (w - tw) / 2, y + (h - 16) / 2 + 1, s, 2, C_TEXT);
    if (focused) frame2(x - 3, y - 3, w + 6, h + 6, C_FOCUS);
}

/* the radio's own font (14 px) at fixed places, so that the longest values do not touch (measured
 * on the emulator: "SOUTH 4" 4..64, "HONBA 10" 84..156, "STICK 5" 176..238, "DORA" 258..306, the
 * indicators (river size, 16 apart) 312..391, "LEFT 70" 418..474) */
/* ic_text is drawn at the display's next frame: let what is queued finish before the area is
 * filled again (else old text would land on top of the new) */
static void wait_text(void)
{
    int n = 0;
    while (ic_text_pending() && n++ < 50) ic_sleep_ms(5);
}

static const char *const SHORT[4] = {"YOU", "\274\323", "\304\262", "\266\320"};
static int cpu_seat(int s) { return netmode && (net.subst >> s & 1); }   /* over the air: the CPU plays it */
static const char *short_name(int s) { return netmode == 2 ? WINDNAME[(s - g.dealer) & 3] : SHORT[(s - HUMAN) & 3]; }
static const int ROW_OF[4] = {3, 0, 1, 2};          /* by place: shimocha, toimen, kamicha, you */
/* who sits there: 0 no name known, 1 a station (its call sign in *c), 2 the CPU all game */
static const char *station_name(int i);
static int who_sits(int s, const char **c)
{
    int j;
    if (!netmode) return s == HUMAN ? 0 : 2;
    if (net.cpu >> s & 1) return 2;
    for (j = 0; j < 4; j++)                              /* an onlooker that did not hear who sits where */
        if (j != s && !(net.cpu >> j & 1) && net.call_of[j] == net.call_of[s]) return 0;
    if (net.call_of[s] >= net.ncall) return 0;
    *c = station_name(net.call_of[s]);
    return **c != 0;
}
/* full mode: "KAMICHA JJ1AAA", "KAMICHA JJ1AAA(CPU)" when the CPU plays for the station, "KAMICHA CPU" */
static char *seat_who(char *p, int s)
{
    const char *c = "";
    int k = who_sits(s, &c), you = netmode != 2 && s == HUMAN;
    p = put_s(p, seat_name(s));
    if (k == 2) return put_s(p, " CPU");
    if (k && !you) { *p++ = ' '; p = put_s(p, c); }
    return cpu_seat(s) ? put_s(p, "(CPU)") : p;
}
/* half mode, 8 letters at most: the call sign (a second one with the same call keeps its "-2"), "KAMI CPU", YOU */
static char *seat_short(char *p, int s)
{
    const char *c = "";
    int k = who_sits(s, &c), n = 0, cut;
    if (netmode != 2 && s == HUMAN) return put_s(p, "YOU");
    if (k == 2 && netmode == 2) { *p++ = *short_name(s); return put_s(p, " CPU"); }   /* "S CPU": SOUTH CPU is too wide */
    if (k != 1) return put_s(put_s(p, short_name(s)), k ? " CPU" : "");
    while (c[n]) n++;
    cut = n > 8 ? n - 8 : 0;                             /* longer than 8 only with "-2", "-3" */
    for (k = 0; k < n; k++) if (k < n - 2 - cut || k >= n - 2) *p++ = c[k];
    *p = 0;
    return p;
}
static int row_y(int s) { return HALF_TOP + 13 + ROW_OF[(s - HUMAN) & 3] * 20; }

static void test_long(void)                          /* tests: the longest content of the half rows */
{
    int s, i;
    for (s = 0; s < 4; s++) {
        g.nriver[s] = 27;                                /* the most one seat can discard in a hand */
        for (i = 0; i < 27; i++) { g.river[s][i] = (uint8_t)((i * 5 + s) % 136); g.rflag[s][i] = (uint8_t)(i == 7 ? MJ_RF_RIICHI : i == 3 ? MJ_RF_CALLED : 0); }
        g.nmeld[s] = 4;
        for (i = 0; i < 4; i++) {
            g.meld[s][i].type = (uint8_t)(i == 3 ? MJ_M_MINKAN : i & 1 ? MJ_M_CHI : MJ_M_PON);
            g.meld[s][i].n = (uint8_t)(i == 3 ? 4 : 3);
            g.meld[s][i].tiles[0] = (uint8_t)((s * 9 + i * 13) % 136);
        }
        for (i = 0; i < 4; i++)
            for (int j = 1; j < g.meld[s][i].n; j++) g.meld[s][i].tiles[j] = (uint8_t)((g.meld[s][i].tiles[0] + 4 * j) % 136);
        g.score[s] = s == 0 ? 100000 : s == 1 ? -12300 : s == 2 ? 31500 : -11300;
        g.riichi[s] = 1;
    }
    au.off = 1;                                          /* the longest button, and no tile goes by itself */
    g.nhand[HUMAN] = (uint8_t)(g.turn == HUMAN && g.phase == MJ_PH_TURN ? 2 : 1);
    for (s = 1; s < 4; s++) g.nhand[s] = s == 1 ? 2 : 1;
    {
        static const uint8_t y[12] = {MJ_Y_SANDOUKOU, MJ_Y_SUUANKOU_TANKI, MJ_Y_CHUUREN9, MJ_Y_SHOUSANGEN, MJ_Y_RYANPEIKOU,
                                      MJ_Y_HONROUTOU, MJ_Y_DRIICHI, MJ_Y_SANKANTSU, MJ_Y_CHINITSU, MJ_Y_SEATWIND, MJ_Y_ROUNDWIND, MJ_Y_DORA};
        mj_result *r = &g.result;
        r->type = MJ_END_RON; r->nwin = 1; r->winner[0] = 1; r->from = 0; r->win_tile = g.hand[1][1];
        r->score[0].nyaku = 12;
        for (i = 0; i < 12; i++) { r->score[0].yaku[i] = y[i]; r->score[0].yhan[i] = (uint8_t)(i == 11 ? 12 : 2); }
        r->score[0].han = 99; r->score[0].fu = 110; r->score[0].limit = 4; r->score[0].yakuman = 0;
    }
    g.honba = 10; g.sticks = 5; g.round_wind = 1; g.kyoku = 3;
}

/* half mode: the compact top line (rows HALF_TOP..HALF_TOP+11), FULL at the right */
static void draw_top_half(void)
{
    static const char *const WIND[4] = {"E", "S", "W", "N"};
    char b[64], *p, t[3];
    int i, rw = g.round_wind & 3, ky = g.kyoku + 1, hb = g.honba, st = g.sticks, nd = g.ndora, left = mj_live_left(&g);
    if (mj_test_top) { rw = 1; ky = 4; hb = 10; st = 5; nd = 5; left = 70; }
    fill(0, HALF_TOP, 330, 12, C_BAR);           /* not the message area 330..436: the message stays */
    fill(436, HALF_TOP, 4, 12, C_BAR);
    p = put_s(b, WIND[rw]); p = put_i(p, ky, 0);
    p = put_s(p, " HONBA "); p = put_i(p, hb, 0);
    p = put_s(p, " STICK "); p = put_i(p, st, 0);
    p = put_s(p, " DORA");
    for (i = 0; i < nd; i++) {
        *p++ = ' ';
        tile_text(mj_test_top ? i * 7 % 34 : MJ_KIND(g.wall[131 - 2 * i]), t);
        p = put_s(p, t);
    }
    p = put_s(p, " LEFT "); put_i(p, left, 0);
    text(4, HALF_TOP + 2, b, 1, C_TEXT);         /* longest: 47 letters, 4..285 */
    rec(440, HALF_TOP, 40, 12);
    fill(440, HALF_TOP, 40, 12, C_BTN);
    raw_text(446, HALF_TOP + 2, "FULL", 1, C_TEXT);
}

/* the message area 330..436 (17 letters): its box is recorded, so that the top line must end before it */
static void draw_msg_half(void)
{
    rec(330, HALF_TOP + 1, 106, 10);
    fill(330, HALF_TOP, 106, 12, C_BAR);
    raw_text(434 - text_w(msg, 1), HALF_TOP + 2, msg, 1, C_FOCUS);
}

/* half mode: one row a seat: its call sign (on red after riichi), the points and * (the dealer),
 * the river (24 at most), one tile a call. Red letters: the CPU plays for the station */
static void draw_row_label(int s)
{
    int y = row_y(s), sub = cpu_seat(s) && !(net.cpu >> s & 1);
    char b[16], *p;
    fill(0, y - 1, 54, 20, C_TABLE);
    if (g.riichi[s]) fill(0, y - 1, 54, 9, C_RIICHI);
    seat_short(b, s);
    text(2, y, b, 1, g.riichi[s] ? C_TEXT : sub ? C_BAD : s == HUMAN ? C_FOCUS : C_SUB);
    p = put_pts(b, g.score[s]);
    if (s == g.dealer) put_s(p, "*");
    text(2, y + 10, b, 1, sub ? C_BAD : C_TEXT);
}

#define HALF_ROW_TILES 24
static int row_hidden(int s) { return g.nriver[s] > HALF_ROW_TILES ? g.nriver[s] - (HALF_ROW_TILES - 1) : 0; }

static void draw_row_tile(int s, int i)
{
    int hid = row_hidden(s), x = 56 + (hid ? i - hid + 1 : i) * 15, y = row_y(s);
    if (hid && i < hid) return;
    draw_tile(x, y, g.river[s][i], 0);
    if (g.rflag[s][i] & MJ_RF_CALLED) ic_gfx_dim((uint32_t)x, (uint32_t)y, RW, RH, 150);
    if (g.rflag[s][i] & MJ_RF_RIICHI) fill(x, y + RH - 2, RW, 2, C_RIICHI);
}

static void draw_row(int s)
{
    int i, y = row_y(s);
    fill(0, y - 1, 480, 20, C_TABLE);
    draw_row_label(s);
    if (row_hidden(s)) {                                 /* the oldest tiles: "+n", tap for full mode */
        char b[4];
        put_s(b, "+");
        put_i(b + 1, row_hidden(s), 0);
        rec(56, y, RW, RH);
        fill(56, y, RW, RH, C_BOX);
        raw_text(57, y + 6, b, 1, C_FOCUS);
    }
    for (i = 0; i < g.nriver[s]; i++) draw_row_tile(s, i);
    for (i = 0; i < g.nmeld[s] && i < 4; i++) {          /* a call: its called tile, a bar by kind */
        const mj_meld *m = &g.meld[s][i];
        int x = 418 + i * 15;
        draw_tile(x, y, m->tiles[0], 0);
        fill(x + 1, y + RH - 2, RW - 2, 2, m->type == MJ_M_CHI ? 0xFF40C0FFu : m->type == MJ_M_PON ? 0xFFFFA020u : 0xFFE040E0u);
    }
}

static void draw_top(void)
{
    if (half_view()) { draw_top_half(); return; }
    wait_text();
    static const char *const WIND[4] = {"EAST ", "SOUTH ", "WEST ", "NORTH "};
    char b[24], *p;
    int i, rw = g.round_wind & 3, ky = g.kyoku + 1, hb = g.honba, st = g.sticks, nd = g.ndora, left = mj_live_left(&g);
    if (mj_test_top) { rw = 1; ky = 4; hb = 10; st = 5; nd = 5; left = 70; }
    fill(0, 0, 480, 22, C_BAR);
    p = put_s(b, WIND[rw]); put_i(p, ky, 0);
    rec(4, 4, 62, 14); rec(84, 4, 72, 14); rec(176, 4, 62, 14); rec(258, 4, 48, 14); rec(418, 4, 56, 14);
    ic_text(4, 4, b, 14, C_TEXT, IC_TEXT_LEFT);
    p = put_s(b, "HONBA "); put_i(p, hb, 0);
    ic_text(84, 4, b, 14, C_TEXT, IC_TEXT_LEFT);
    p = put_s(b, "STICK "); put_i(p, st, 0);
    ic_text(176, 4, b, 14, C_TEXT, IC_TEXT_LEFT);
    ic_text(258, 4, "DORA", 14, C_TEXT, IC_TEXT_LEFT);
    for (i = 0; i < nd; i++) draw_tile(312 + i * 16, 2, mj_test_top ? (i * 7 % 34) * 4 + 3 : g.wall[131 - 2 * i], 0);
    p = put_s(b, "LEFT "); put_i(p, left, 0);
    ic_text(474, 4, b, 14, C_TEXT, IC_TEXT_RIGHT);
}

static void draw_label(int s)
{
    if (half_view()) { draw_row_label(s); return; }
    const seatpos *sp = &SP[(s - HUMAN) & 3];
    char b[48], *p;
    int w, x, y = sp->ly, left = sp->align == 0;
    p = seat_who(b, s);
    if (sp->align != 1) {                   /* a side seat: who, under it the points * R. Longest: "KAMICHA 8J1ABCDE-2(CPU)" 124 */
        fill(left ? 0 : 348, y - 1, 132, 10, C_TABLE);
        text(left ? sp->lx : sp->lx - text_w(b, 1), y, b, 1, C_SUB);
        y += 11;
        p = b;
        fill(left ? 0 : 380, y - 1, 100, 9, C_TABLE);
    } else {
        *p++ = ' ';
        fill(sp->lx - 104, y - 1, 208, 10, C_TABLE);
    }
    p = put_pts(p, g.score[s]);
    if (s == g.dealer) put_s(p, " *");      /* * = the dealer (oya), on whichever seat it is */
    w = text_w(b, 1) + (g.riichi[s] ? 14 : 0);
    x = left ? sp->lx : sp->align == 1 ? sp->lx - w / 2 : sp->lx - w;
    text(x, y, b, 1, sp->align == 1 ? C_SUB : C_TEXT);
    if (g.riichi[s]) {
        rec(x + w - 10, y - 1, 10, 9);
        fill(x + w - 10, y - 1, 10, 9, C_RIICHI);
        raw_text(x + w - 8, y, "R", 1, C_TEXT);
    }
}

static void draw_river_tile(int s, int i)
{
    const seatpos *sp = &SP[(s - HUMAN) & 3];
    if (half_view()) { draw_row_tile(s, i); return; }
    int x = sp->rx + (i % sp->rp) * 15, y = sp->ry + (i / sp->rp) * 20;
    draw_tile(x, y, g.river[s][i], 0);
    if (g.rflag[s][i] & MJ_RF_CALLED) ic_gfx_dim((uint32_t)x, (uint32_t)y, RW, RH, 150);
    if (g.rflag[s][i] & MJ_RF_RIICHI) fill(x, y + RH - 2, RW, 2, C_RIICHI);
}

/* melds from (x0, y0), per tiles a row; per 0: on the hand row, right-aligned at x 476 */
/* one call as 3 tiles; a kan (4 tiles) gets a bar under its 3 */
static void draw_meld(int x, int y, const mj_meld *m)
{
    int j;
    for (j = 0; j < 3; j++) draw_tile(x + j * 15, y, m->tiles[j], 0);
    if (m->n == 4) fill(x + 1, y + RH - 2, 43, 2, 0xFFE040E0u);
}

static void draw_melds(int s, int x0, int y0, int per)
{
    int i, col = 0, x = x0, y = y0;
    if (!per) {                                          /* the hand row: right-aligned */
        x = 476 - g.nmeld[s] * 48 + 3;
        for (i = 0; i < g.nmeld[s]; i++, x += 48) draw_meld(x, 246, &g.meld[s][i]);
        return;
    }
    for (i = 0; i < g.nmeld[s]; i++) {
        if (col + 3 > per) { col = 0; x = x0; y += 20; }
        if (mj_chat && per == 3 && i == 3) { x = 126; y = y0; }   /* off the chat line: left of the river */
        draw_meld(x, y, &g.meld[s][i]);
        x += 47;
        col += 3;
    }
}

static void draw_seat(int s)
{
    const seatpos *sp = &SP[(s - HUMAN) & 3];
    int i;
    if (half_view()) { draw_row(s); return; }
    fill(sp->ax, sp->ay, sp->aw, mj_chat && sp->mw == 3 ? 61 : sp->ah, C_TABLE);   /* not the chat line under it */
    draw_label(s);
    for (i = 0; i < g.nriver[s]; i++) draw_river_tile(s, i);
    if (sp->mw) draw_melds(s, sp->mx, sp->my, sp->mw);
}

static int discard_ok(int id, int riichi)
{
    int i;
    for (i = 0; i < nacts; i++) {
        int t = acts[i].tile;
        if (acts[i].type == (riichi ? MJ_A_RIICHI : MJ_A_DISCARD) && MJ_KIND(t) == MJ_KIND(id) &&
            (tile_index(t) >= 34) == (tile_index(id) >= 34)) return i;
    }
    return -1;
}

/* What the hand row shows now. A move of the cursor or a new tile redraws only what changed: on
 * the radio one hand tile takes about 20 ms to draw, and clearing the row and drawing all 14 tiles
 * at each turn of MULTI made the row flicker for about 0.3 s (the owner's video, 2026-12-14). A
 * tile is drawn over the old one (every pixel of its picture is opaque), so nothing is blank. */
static struct {
    int valid, half, n, ds, nmeld, mtiles, focus, nbtn, bfocus, rsel;
    int id[14], btn[4];
    uint32_t dim;
} hd;

static int sx(int i, int ds, int hv) { return hv ? 4 + i * 23 + (i == ds ? 5 : 0) : 4 + i * 31 + (i == ds ? 6 : 0); }
static int meld_tiles(void)
{
    int i, n = 0;
    for (i = 0; i < g.nmeld[HUMAN]; i++) n += g.meld[HUMAN][i].n;
    return n;
}
/* half mode: your calls at a fixed place right of the hand (where its last tile, the drawn one,
 * ends), so that they do not move when a tile is drawn or discarded */
static int half_meld_x(void) { int m = g.nmeld[HUMAN]; return 4 + (13 - 3 * m) * 23 + 5 + MW + 6; }

static const char *hbtn_label(int t)
{
    return t >= BT_AUTO_ON ? btn_label(t) : t == MJ_A_TSUMO ? "\302\323" : t == MJ_A_RIICHI ? (riichi_sel ? "BACK" : "\330\260\301") : t == MJ_A_ANKAN ? "\266\335" : "\267\255\263\274\255";
}

static void draw_meld(int x, int y, const mj_meld *m);
static void hand_button(int i, int hv, int focused)
{
    const int bw = btn_wide(btn_type[i], hv);
    if (hv) {
        int x = hbtn_x(i), y = HAND_Y_HALF, tw = text_w(hbtn_label(btn_type[i]), 1);
        rec(x, y + 1, bw, HB_H);
        ic_gfx_rrect((uint32_t)x, (uint32_t)(y + 1), (uint32_t)bw, HB_H, 3, C_BTN, C_BTN, C_BTN_EDGE);
        raw_text(x + (bw - tw) / 2, y + 11, hbtn_label(btn_type[i]), 1, C_TEXT);
        if (focused) frame2(x - 1, y - 1, bw + 2, HB_H + 4, C_FOCUS);
        return;
    }
    button(btn_x(i), BTN_Y, bw, BTN_H, (btn_type[i] == MJ_A_RIICHI && riichi_sel) ? "CANCEL" : btn_label(btn_type[i]), focused);
}
static void clear_hand_button(int i, int hv)
{
    if (hv) fill(hbtn_x(i) - 1, HAND_Y_HALF - 1, btn_wide(hd.btn[i], 1) + 2, HB_H + 4, C_TABLE);
    else fill(btn_x(i) - 3, BTN_Y - 3, btn_wide(hd.btn[i], 0) + 6, BTN_H + 6, C_TABLE);
}

static void draw_hand(void)
{
    int i, hv, w, h, y, ft, bf, whole, btns;
    uint32_t dim = 0, dirty = 0;
    hand_order();
    make_buttons();
    hv = half_view();
    w = hv ? MW : HW; h = hv ? MH : HH; y = hv ? HAND_Y_HALF : HAND_Y;
    for (i = 0; i < ndisp; i++) if (riichi_sel && discard_ok(disp[i], 1) < 0) dim |= 1u << i;
    ft = (mj_waiting && !prompt && focus >= 0 && focus < ndisp) ? focus : -1;
    bf = (mj_waiting && !prompt && focus >= ndisp && focus < ndisp + nbtn) ? focus - ndisp : -1;
    whole = !hd.valid || hd.half != hv || hd.nmeld != g.nmeld[HUMAN] || hd.mtiles != meld_tiles();
    btns = whole || hd.nbtn != nbtn || hd.bfocus != bf || hd.rsel != riichi_sel || differ(hd.btn, btn_type, (int)sizeof hd.btn);
    if (hd.valid && btns)                                /* the old buttons (a full redraw has filled them already) */
        for (i = 0; i < hd.nbtn; i++) clear_hand_button(i, hd.half);
    if (whole) {
        if (hv) fill(0, y - 2, 480, 272 - y + 2, C_TABLE);
        else { fill(0, 214, 480, 58, C_TABLE); fill(0, BTN_Y - 4, 186, BTN_H + 8, C_TABLE); }
        dirty = (1u << ndisp) - 1;
    } else {
        /* the old cursor: outside the tile in full mode (in the 2 px between tiles), on it in half mode */
        if (hd.focus >= 0 && (hd.focus != ft || hd.ds != drawn_slot || hd.n != ndisp || disp[hd.focus] != hd.id[hd.focus])) {
            if (hv) { if (hd.focus < ndisp) dirty |= 1u << hd.focus; }
            else frame2(sx(hd.focus, hd.ds, 0) - 2, y - 2, w + 4, h + 4, C_TABLE);
        }
        for (i = 0; i < hd.n; i++) {                     /* what the old tiles leave uncovered */
            int xo = sx(i, hd.ds, hv), xn = sx(i, drawn_slot, hv);
            if (i >= ndisp) fill(xo, y, w, h, C_TABLE);
            else if (xn > xo) fill(xo, y, xn - xo, h, C_TABLE);
            else if (xn < xo) fill(xn + w, y, xo - xn, h, C_TABLE);
        }
        for (i = 0; i < ndisp; i++)
            if (i >= hd.n || sx(i, hd.ds, hv) != sx(i, drawn_slot, hv) || hd.id[i] != disp[i] || ((hd.dim ^ dim) >> i & 1))
                dirty |= 1u << i;
        if (!hv && hd.ds != drawn_slot && hd.ds >= 0) fill(sx(hd.ds, hd.ds, 0) + 3, 216, 24, 8, C_TABLE);
    }
    for (i = 0; i < ndisp; i++) {
        int x = sx(i, drawn_slot, hv);
        if (!(dirty >> i & 1)) continue;
        draw_tile(x, y, disp[i], hv ? 2 : 1);
        if (dim >> i & 1) ic_gfx_dim((uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h, 140);
    }
    if (!hv && drawn_slot >= 0 && (whole || hd.ds != drawn_slot)) text(slot_x(drawn_slot) + 3, 216, "DRAW", 1, C_FOCUS);
    if (whole) {
        if (hv) {                                        /* your calls: 3 river-size tiles each (a kan: a bar under them) */
            int x = half_meld_x();
            for (i = 0; i < g.nmeld[HUMAN]; i++, x += 48) draw_meld(x, y + 6, &g.meld[HUMAN][i]);
        } else draw_melds(HUMAN, 0, 0, 0);
    }
    if (btns) for (i = 0; i < nbtn; i++) hand_button(i, hv, i == bf);
    if (ft >= 0) {
        if (hv) frame2(slot_x(ft), y, w, h, C_FOCUS);
        else frame2(slot_x(ft) - 2, y - 2, w + 4, h + 4, C_FOCUS);
    }
    if (focus >= 0 && focus < ndisp) mj_focus_xy = (uint32_t)(slot_x(focus) + w / 2) << 16 | (uint32_t)(y + h / 2);
    hd.valid = 1; hd.half = hv; hd.n = ndisp; hd.ds = drawn_slot; hd.nmeld = g.nmeld[HUMAN]; hd.mtiles = meld_tiles();
    hd.focus = ft; hd.nbtn = nbtn; hd.bfocus = bf; hd.rsel = riichi_sel; hd.dim = dim;
    memcpy(hd.id, disp, sizeof hd.id); memcpy(hd.btn, btn_type, sizeof hd.btn);
}

static void draw_msg(void)
{
    if (half_view()) { draw_msg_half(); return; }
    rec(300, 189, 177, 17);
    fill(300, 189, 180, 19, C_TABLE);
    raw_text(476 - text_w(msg, 2), 190, msg, 2, C_FOCUS);
}

static void set_msg(const char *a, const char *b)
{
    char *p = put_s(msg, a);
    if (b) { *p++ = ' '; put_s(p, b); }
    msg_ver++;
}

/* a station of the table by its call sign; a second one with the same call sign as "-2", a third "-3"
 * (tests often use one call sign; the table tells them apart by their tags, mj_net.h version 2) */
static const char *station_name(int i)
{
    static char b[MJN_CALL + 3];
    char *p;
    int k, n = 1;
    if (i < 0 || i > 3) return "";
    for (k = 0; k < i; k++) if (!differ(net.call[k], net.call[i], MJN_CALL + 1)) n++;
    p = put_s(b, net.call[i]);
    if (n > 1) { *p++ = '-'; *p++ = (char)('0' + n); *p = 0; }
    return b;
}

/* ---- the call prompt (and the choice of kan) ---- */
/* the word on a button, and the tiles it calls (ids, 0..2; a chi's two from the hand, which the
 * engine lists lower first, mj_game.c): the tiles are drawn at the button's right end as small
 * pictures, not as letters ("P" for the white dragon was not understood) */
static int popt_label(int i, char *o, int *t)
{
    const mj_action *a = &popt[i];
    const char *w = "\266\335";                         /* a kan */
    int n = 1;
    t[0] = a->tile;
    switch (a->type) {
    case MJ_A_RON: w = "\333\335"; n = 0; break;
    case MJ_A_PON: w = "\316\337\335"; break;
    case MJ_A_ANKAN: t[0] = a->t1 << 2; break;
    case MJ_A_MINKAN: case MJ_A_KAKAN: break;
    case MJ_A_CHI: w = "\301\260"; t[0] = a->t1; t[1] = a->t2; n = 2; break;
    default: w = prompt_kan ? "CANCEL" : "PASS"; n = 0;   /* MJ_A_PASS, the only other one offered */
    }
    put_s(o, w);
    return n;
}
/* the tiles (river size, 1 apart), their right end at x */
static void popt_draw(const int *t, int n, int x, int y)
{
    int j;
    for (j = 0; j < n; j++) draw_tile(x - (n - j) * (RW + 1), y, t[j], 0);
}

static int popt_w(int i)
{
    char b[16];
    int t[2], n = popt_label(i, b, t);
    return text_w(b, 1) + n * (RW + 1) + 14;
}

static void popt_rect(int i, int *x, int *y)
{
    if (half_view()) {                                   /* one line after "KAMI / Call?" and the tile */
        int j, px = 76, py = HAND_Y_HALF;
        for (j = 0; j < i; j++) {
            px += popt_w(j) + 4;
            if (px + popt_w(j + 1) > 476) { px = 76; py -= 32; }
        }
        *x = px; *y = py;
        return;
    }
    *x = 52 + (i % 3) * 128; *y = 112 + (i / 3) * 32;
}
static int popt_bw(int i) { return half_view() ? popt_w(i) : 120; }
static int popt_bh(void) { return half_view() ? 28 : 26; }

static void draw_prompt_half(void)
{
    char b[24];
    int i, x, y, top = HAND_Y_HALF;
    if (mj_rec) mj_nrects = 0;
    for (i = 0; i < npopt; i++) { popt_rect(i, &x, &y); if (y < top) top = y; }
    fill(0, top - 2, 480, 272 - top + 2, C_BOX);
    if (prompt_kan) text(4, HAND_Y_HALF + 10, "KAN?", 1, C_TEXT);
    else {
        text(4, HAND_Y_HALF + 4, SHORT[(g.last_from - HUMAN) & 3], 1, C_TEXT);
        text(4, HAND_Y_HALF + 16, "Call?", 1, C_TEXT);
        draw_tile(46, HAND_Y_HALF, g.last_tile, 2);
    }
    for (i = 0; i < npopt; i++) {
        int w = popt_w(i), t[2], n;
        popt_rect(i, &x, &y);
        n = popt_label(i, b, t);
        rec(x, y, w, 28);
        ic_gfx_rrect((uint32_t)x, (uint32_t)y, (uint32_t)w, 28, 3, C_BTN, C_BTN, C_BTN_EDGE);
        raw_text(x + 6, y + 10, b, 1, C_TEXT);
        popt_draw(t, n, x + w - 6, y + 5);
        if (i == prompt_focus) frame2(x - 2, y - 2, w + 4, 32, C_FOCUS);
    }
    popt_rect(npopt - 1, &x, &y);
    mj_pass_xy = (uint32_t)(x + 10) << 16 | (uint32_t)(y + 12);
}

static void draw_prompt(void)
{
    char b[24], *p;
    int i, x, y, h = 112 + ((npopt + 2) / 3) * 32 - 44 + 12;
    if (half_view()) { draw_prompt_half(); return; }
    if (mj_rec) mj_nrects = 0;
    fill(40, 44, 400, h, C_BOX);
    frame2(40, 44, 400, h, C_BTN_EDGE);
    if (prompt_kan) text(56, 56, "KAN?", 2, C_TEXT);
    else {
        p = put_s(b, seat_name(g.last_from));
        put_s(p, " discarded");
        text(56, 56, b, 2, C_TEXT);
        text(56, 82, "Call?", 2, C_TEXT);
        draw_tile(380, 54, g.last_tile, 1);
    }
    for (i = 0; i < npopt; i++) {
        int t[2], n;
        popt_rect(i, &x, &y);
        n = popt_label(i, b, t);
        button(x, y, 120, 26, b, i == prompt_focus);
        popt_draw(t, n, x + 114, y + 4);
    }
    popt_rect(npopt - 1, &x, &y);
    mj_pass_xy = (uint32_t)(x + 60) << 16 | (uint32_t)(y + 13);
}

/* the call prompt: only the cursor moved, so move its frame (the frames lie in the gaps between
 * the buttons) instead of drawing the whole box again */
static void draw_prompt_focus(int old)
{
    int x, y;
    if (old == prompt_focus) return;
    popt_rect(old, &x, &y);
    if (half_view()) frame2(x - 2, y - 2, popt_w(old) + 4, 32, C_BOX);
    else frame2(x - 3, y - 3, 126, 32, C_BOX);
    popt_rect(prompt_focus, &x, &y);
    if (half_view()) frame2(x - 2, y - 2, popt_w(prompt_focus) + 4, 32, C_FOCUS);
    else frame2(x - 3, y - 3, 126, 32, C_FOCUS);
}

static void open_prompt(int kan)
{
    int i;
    npopt = 0;
    prompt_kan = kan;
    for (i = 0; i < nacts && npopt < 8; i++) {
        int t = acts[i].type;
        if (kan ? (t == MJ_A_ANKAN || t == MJ_A_KAKAN) : (t != MJ_A_PASS)) popt[npopt++] = acts[i];
    }
    memset(&popt[npopt], 0, sizeof popt[0]);
    popt[npopt++].type = MJ_A_PASS;
    prompt_focus = npopt - 1;
    prompt = 1;
    mj_prompt_n = (uint32_t)npopt;
}

/* ---- other screens ---- */
static void title(const char *s)
{
    fill(0, 0, 480, 272, IC_COL_BG);
    fill(0, 0, 480, 24, IC_COL_TITLE_BG);
    fill(0, 23, 480, 1, IC_COL_FRAME);
    text(240 - text_w(s, 2) / 2, 4, s, 2, C_TEXT);
}

static const char *const MENU[5] = {"CONTINUE", "NEW GAME", "RULES", "HIGH SCORES", "DV TABLE"};
static void draw_menu(void)
{
    int i;
    title("MAHJONG");
    for (i = 0; i < 5; i++) {
        int y = 34 + i * 40, en = i || has_save;
        if (i == menu_sel) fill(60, y, 360, 34, IC_COL_SELECT);
        text(80, y + 9, i == 4 && !ic_has("dv.read") ? "FM TABLE" : MENU[i], 2, !en ? IC_COL_TEXT_SUB : i == menu_sel ? 0xFF000000u : C_TEXT);
    }

    text(60, 236, "MULTI: TURN TO MOVE, PRESS TO CHOOSE", 1, C_SUB);
    text(60, 250, "EXIT: CLOSE (THE GAME IS SAVED)", 1, C_SUB);
}

static void draw_rules(void)
{
    int i;
    title("RULES");
    for (i = 0; i < 8; i++) {
        int y = 28 + i * 26, on = ic_setting_int(RULE_KEY[i]) != 0;
        uint32_t c = i == rules_sel ? 0xFF000000u : C_TEXT;
        if (i == rules_sel) fill(20, y, 440, 24, IC_COL_SELECT);
        text(36, y + 4, RULE_NAME[i], 2, c);
        text(400, y + 4, on ? "ON" : "OFF", 2, i == rules_sel ? c : on ? C_GOOD : IC_COL_TEXT_SUB);
    }
    text(36, 240, "START 27,000 / RETURN 30,000 (fixed)", 1, C_SUB);
    text(36, 254, "PRESS: ON/OFF   EXIT: SAVE AND BACK", 1, C_SUB);
}

static void draw_scores(void)
{
    int i;
    title("HIGH SCORES");
    text(20, 30, "RANK", 2, C_SUB);
    text(90, 30, "SCORE", 2, C_SUB);
    text(184, 30, "POINTS", 2, C_SUB);
    text(282, 30, "GAME", 2, C_SUB);
    text(352, 30, "DATE", 2, C_SUB);
    for (i = 0; i < 10; i++) {
        char b[16], *p;
        int y = 52 + i * 21;
        put_i(b, i + 1, 0);
        text(32, y, b, 2, C_TEXT);
        if (i >= nhs) continue;
        put_k(b, hs[i].score);
        text(90, y, b, 2, hs[i].score >= 0 ? C_GOOD : C_BAD);
        put_pts(b, hs[i].points);
        text(184, y, b, 2, C_TEXT);
        text(282, y, hs[i].game ? "HAN" : "TON", 2, C_TEXT);
        if (hs[i].y) {
            p = put_i(b, 2000 + hs[i].y, 0); *p++ = '-';
            *p++ = (char)('0' + hs[i].m / 10); *p++ = (char)('0' + hs[i].m % 10); *p++ = '-';
            *p++ = (char)('0' + hs[i].d / 10); *p++ = (char)('0' + hs[i].d % 10); *p = 0;
            text(352, y, b, 2, C_TEXT);
        }
    }
}

static void draw_result_half(void)
{
    static const char *const LIM[6] = {"", " \317\335\266\336\335", " \312\310\317\335", " \312\336\262\317\335", " \273\335\312\336\262\317\335", " \324\270\317\335"};
    const mj_result *r = &g.result;
    char b[96], *p;
    int i, x = 4, y = HALF_TOP + 16;
    fill(0, HALF_TOP, 480, HALF_H, C_TABLE);
    fill(0, HALF_TOP, 480, 12, C_BAR);
    if (r->type == MJ_END_TSUMO || r->type == MJ_END_RON) {
        const mj_score *s = &r->score[0];
        int w = r->winner[0];
        p = put_s(b, r->type == MJ_END_TSUMO ? "\302\323 " : "\333\335 ");
        p = put_s(p, short_name(w));
        if (r->type == MJ_END_RON) { p = put_s(p, " <- "); p = put_s(p, short_name(r->from)); }
        p = put_s(p, "   ");
        if (s->yakuman) p = put_s(p, "\324\270\317\335");
        else { p = put_i(p, s->fu, 0); p = put_s(p, "\314 "); p = put_i(p, s->han, 0); p = put_s(p, "\312\335"); put_s(p, LIM[s->limit]); }
        text(4, HALF_TOP + 2, b, 1, C_FOCUS);
        for (i = 0; i < g.nhand[w]; i++) draw_tile(4 + i * 15, y, g.hand[w][i], 0);
        for (i = 0; i < g.nmeld[w] && i < 4; i++) draw_tile(4 + 15 * 14 + 6 + i * 15, y, g.meld[w][i].tiles[0], 0);
        {   /* the yaku in up to 5 lines of 78 letters (468 px), rows 186..232: all 12 of the longest fit */
            int line = 0;
            p = b;
            *p = 0;
            for (i = 0; i < s->nyaku && line < 5; i++) {
                char item[24], *q = put_s(item, yaku_name(s->yaku[i]));
                *q++ = ' ';
                put_i(q, s->yhan[i], 0);
                if (p != b && text_w(b, 1) + 12 + text_w(item, 1) > 468) {
                    text(4, y + 24 + line * 10, b, 1, C_TEXT);
                    line++;
                    p = b;
                    *p = 0;
                    if (line >= 5) break;
                }
                if (p != b) p = put_s(p, ", ");
                p = put_s(p, item);
            }
            if (line < 5 && p != b) text(4, y + 24 + line * 10, b, 1, C_TEXT);
        }
    } else {
        p = put_s(b, r->type == MJ_END_EXHAUST ? "\330\255\263\267\256\270   \303\335\312\337\262:" : r->type == MJ_END_KYUSHU ? "\304\301\255\263\330\255\263\267\256\270 (\267\255\263\274\255)" : "\304\301\255\263\330\255\263\267\256\270 (\273\335\301\254\316\263)");
        if (r->type == MJ_END_EXHAUST) {
            for (i = 0; i < 4; i++) if (r->tenpai >> i & 1) { *p++ = ' '; p = put_s(p, short_name(i)); }
            if (!r->tenpai) put_s(p, " \305\274");
        }
        text(4, HALF_TOP + 2, b, 1, C_FOCUS);
    }
    for (i = 0; i < 4; i++) {
        int xx = 4 + i * 118;
        p = put_s(b, short_name(i)); *p++ = ' ';
        put_delta(p, r->delta[i]);
        text(xx, 238, b, 1, r->delta[i] > 0 ? C_GOOD : r->delta[i] < 0 ? C_BAD : C_TEXT);
        put_pts(b, g.score[i]);
        text(xx, 250, b, 1, C_TEXT);
    }
    text(380, 262, "TAP TO GO ON", 1, C_SUB);
    (void)x;
}

static void draw_result(void)
{
    if (mj_test_long) {
        int i;
        for (i = 0; i < 4; i++) { g.result.delta[i] = i == 1 ? -12000 : 32000; g.score[i] = i == 1 ? 100000 : -12300; }
    }
    if (half) { draw_result_half(); return; }
    static const char *const LIM[6] = {"", "\317\335\266\336\335", "\312\310\317\335", "\312\336\262\317\335", "\273\335\312\336\262\317\335", "\324\270\317\335"};
    const mj_result *r = &g.result;
    char b[40], *p;
    int i;
    fill(0, 0, 480, 272, C_TABLE);
    if (r->type == MJ_END_TSUMO || r->type == MJ_END_RON) {
        const mj_score *s = &r->score[0];
        int w = r->winner[0], x = 4;
        p = put_s(b, r->type == MJ_END_TSUMO ? "\302\323  " : "\333\335  ");
        p = put_s(p, seat_name(w));
        if (r->type == MJ_END_RON) { p = put_s(p, " <- "); put_s(p, seat_name(r->from)); }
        text(8, 6, b, 2, C_FOCUS);
        {
            int srt[14], n = g.nhand[w], j;
            for (i = 0; i < n; i++) {                       /* sorted, the winning tile last */
                int id = g.hand[w][i];
                for (j = i; j > 0 && srt[j - 1] > id; j--) srt[j] = srt[j - 1];
                srt[j] = id;
            }
            for (i = 0; i < n; i++) {
                if (srt[i] == r->win_tile && (r->type == MJ_END_RON || r->type == MJ_END_TSUMO)) {
                    for (j = i; j < n - 1; j++) srt[j] = srt[j + 1];
                    srt[n - 1] = r->win_tile;
                    break;
                }
            }
            for (i = 0; i < n; i++, x += 30) draw_tile(x + (i == n - 1 ? 4 : 0), 28, srt[i], 1);
            x += 4;
        }
        x += 6;
        for (i = 0; i < g.nmeld[w]; i++) {
            int j;
            for (j = 0; j < g.meld[w][i].n; j++, x += 15) draw_tile(x, 51, g.meld[w][i].tiles[j], 0);
            x += 3;
        }
        for (i = 0; i < s->nyaku && i < 12; i++) {
            int cx = i < 6 ? 8 : 244, cy = 78 + (i % 6) * 18;
            p = put_s(b, yaku_name(s->yaku[i]));
            *p++ = ' ';
            p = put_i(p, s->yhan[i], 0);
            if (s->yaku[i] >= MJ_Y_YAKUMAN_FIRST && s->yaku[i] < MJ_Y_DORA) put_s(p, "x");
            text(cx, cy, b, 2, C_TEXT);
        }
        p = b;
        if (s->yakuman) put_s(p, "\324\270\317\335");
        else {
            p = put_i(p, s->fu, 0); p = put_s(p, "\314 ");
            p = put_i(p, s->han, 0); p = put_s(p, "\312\335 ");
            put_s(p, LIM[s->limit]);
        }
        text(8, 186, b, 2, C_FOCUS);
        if (r->nwin > 1) text(300, 186, "\300\336\314\336\333\335", 2, C_FOCUS);
    } else {
        text(8, 6, r->type == MJ_END_EXHAUST ? "\330\255\263\267\256\270" : r->type == MJ_END_KYUSHU ? "\304\301\255\263\330\255\263\267\256\270 (\267\255\263\274\255)" : "\304\301\255\263\330\255\263\267\256\270 (\273\335\301\254\316\263)",
             2, C_FOCUS);
        if (r->type == MJ_END_EXHAUST) {
            p = put_s(b, "\303\335\312\337\262:");
            for (i = 0; i < 4; i++) if (r->tenpai >> i & 1) { *p++ = ' '; p = put_s(p, seat_name(i)); }
            if (!r->tenpai) put_s(p, " \305\274");
            text(8, 40, b, 2, C_TEXT);
        }
    }
    for (i = 0; i < 4; i++) {                          /* "SHIMOCHA -12,000 (100,000)": 26 letters, 312 px */
        int yy = 206 + i * 16;
        p = put_s(b, seat_name(i)); *p++ = ' ';
        p = put_delta(p, r->delta[i]); p = put_s(p, " (");
        p = put_pts(p, g.score[i]); put_s(p, ")");
        text(8, yy, b, 2, r->delta[i] > 0 ? C_GOOD : r->delta[i] < 0 ? C_BAD : C_TEXT);
    }
    text(400, 262, "PRESS MULTI", 1, C_SUB);
}

static void draw_final(void)
{
    uint8_t rank[4];
    int32_t res[4];
    int i;
    mj_final(&g, rank, res);
    title("GAME OVER");
    text(40, 40, "RANK PLAYER      POINTS   RESULT", 2, C_SUB);
    for (i = 0; i < 4; i++) {
        char b[24];
        int s = rank[i], y = 70 + i * 34;
        put_i(b, i + 1, 0);
        text(56, y, b, 2, C_TEXT);
        text(100, y, seat_name(s), 2, s == HUMAN ? C_FOCUS : C_TEXT);
        put_pts(b, g.score[s]);
        text(232, y, b, 2, C_TEXT);
        put_k(b, res[s]);
        text(352, y, b, 2, res[s] >= 0 ? C_GOOD : C_BAD);
    }
    text(40, 220, g.rules.east_only ? "EAST ONLY (TON)" : "EAST-SOUTH (HAN)", 2, C_SUB);
    text(300, 254, "PRESS MULTI", 1, C_SUB);
}

/* ---- the chat (DV and FM tables, whole screen only) ---- */
static int chat_here(void) { return mj_chat && !half_view() && (screen == SC_GAME || screen == SC_RESULT || screen == SC_FINAL); }
static void chat_sync(void)
{
    mj_chat->where = screen == SC_RESULT ? MJC_ON_RESULT : screen == SC_FINAL ? MJC_ON_FINAL : MJC_ON_GAME;
    mj_chat->turn = (uint8_t)(screen == SC_GAME && mj_waiting && !prompt);
    mj_chat->msg = msg;
}
static uint32_t chat_seen;               /* the line drawn last (its ver), and the head's seconds */
static void draw_chat(void)
{
    if (!chat_here()) return;
    chat_sync();
    chat_seen = mj_chat->c.ver;
    if (mj_chat->open <= CH_PHRASE) mj_chat->draw();
    if (mj_chat->open) mj_chat->panel();
}

static void draw_game_full(void)
{
    int s;
    if (mj_test_long) test_long();
    if (half_view()) {
        fill(0, HALF_TOP, 480, HALF_H, C_TABLE);
        draw_top_half();
        for (s = 0; s < 4; s++) draw_row(s);
        draw_hand();
        draw_msg_half();
        if (prompt) draw_prompt();
        return;
    }
    fill(0, 0, 480, 272, C_TABLE);
    draw_top();
    for (s = 0; s < 4; s++) draw_seat(s);
    draw_hand();
    draw_msg();
    draw_chat();
    if (prompt) draw_prompt();
}

static void render(void)
{
    snap now;
    int s, i, seats, chat = chat_here() ? mj_chat->open : 0;
    if (mj_chat) {
        mj_chat->c.rest = screen == SC_RESULT;
        if (mj_chat->open && (!chat || prompt)) { mj_chat->close(); chat = 0; }   /* a call: its box first */
        if (mj_chat->redraw) { mj_chat->redraw = 0; full = 1; }
    }
    if (screen == SC_GAME && !full) {
        take_snap(&now);
        if (now.prompt != last.prompt) full = 1;
        if (chat && !full) {                     /* the panel stays; only its first line follows the game */
            static uint16_t left_was;
            if (now.waiting != last.waiting || now.msg_ver != last.msg_ver || mj_chat->left != left_was) { chat_sync(); mj_chat->head(); }
            left_was = mj_chat->left;
            memcpy(&last, &now, sizeof last);
            return;
        }
    }
    if (full) {
        full = 0;
        hd.valid = 0;
        mj_draws++;
        mj_nrects = 0;
        wait_text();
        switch (screen) {
        case SC_MENU: draw_menu(); break;
        case SC_GAME: if (chat <= CH_PHRASE) draw_game_full(); else draw_chat(); break;   /* a keyboard covers it all */
        case SC_RESULT:
            if (netmode == 1) {   /* the hand that ended (the next one is already dealt) */
                static mj_game keep;
                memcpy(&keep, &g, sizeof g); memcpy(&g, &scratch, sizeof g);
                draw_result();
                memcpy(&g, &keep, sizeof g);
            } else draw_result();
            break;
        case SC_NET: draw_net(); break;
        case SC_FINAL: draw_final(); break;
        case SC_RULES: draw_rules(); break;
        case SC_SCORES: draw_scores(); break;
        default: break;
        }
        if (screen != SC_GAME) draw_chat();
        if (half_view()) ic_overlay_window(HALF_TOP, HALF_H);
        else ic_overlay_window(0, 272);
        ic_overlay_show(1);
        mj_half = (uint32_t)half_view();
        if (screen == SC_GAME) take_snap(&last);
        return;
    }
    if (chat_here() && !chat && !prompt && chat_seen != mj_chat->c.ver) draw_chat();
    if (screen != SC_GAME) return;
    if (now.live != last.live || now.honba != last.honba || now.sticks != last.sticks || now.ndora != last.ndora ||
        now.testtop != last.testtop)
        draw_top();
    seats = 0;
    for (s = 0; s < 4; s++) {
        if (now.nmeld[s] != last.nmeld[s] || now.ncalled[s] != last.ncalled[s] || now.nriver[s] < last.nriver[s] ||
            (half_view() && now.nriver[s] > HALF_ROW_TILES && now.nriver[s] != last.nriver[s])) {
            draw_seat(s);
            seats = 1;
            continue;
        }
        for (i = last.nriver[s]; i < now.nriver[s]; i++) draw_river_tile(s, i);
        if (now.score[s] != last.score[s] || now.riichi[s] != last.riichi[s]) draw_label(s);
    }
    if (differ(now.hand, last.hand, 14) || now.nhand != last.nhand || now.drawn != last.drawn || now.focus != last.focus ||
        now.rsel != last.rsel || now.waiting != last.waiting || now.nbtn != last.nbtn || now.nmeld[HUMAN] != last.nmeld[HUMAN])
        draw_hand();
    else if (seats && nbtn && !half_view()) hand_button(0, 0, 0);    /* [AUTO: ON]: the left seat's area reaches its top edge */
    if (now.msg_ver != last.msg_ver) draw_msg();
    take_snap(&last);
}

/* ---- playing ---- */
static void after_submit(void)
{
    mj_waiting = 0;
    prompt = 0;
    riichi_sel = 0;
}

static void human_turn_start(void)
{
    nacts = mj_legal(&g, HUMAN, acts, 64);
    if (nacts > 64) nacts = 64;
    mj_waiting = 1;
    au.at = ic_tick_count();
    hand_order();
    make_buttons();
    focus = drawn_slot >= 0 ? drawn_slot : ndisp - 1;
}

static void submit_human(const mj_action *a)
{
    if (a->type == MJ_A_RIICHI) set_msg("YOU", "\330\260\301");
    if (netmode ? np.choose(&net, a) : mj_submit(&g, HUMAN, a)) ic_log("mj.refused");
    else mj_actions++;
    after_submit();
}

static void auto_toggle(void)
{
    au.off = !au.off;
    au.at = ic_tick_count();
    ic_log_u32("mj.auto", (uint32_t)!au.off);
}

/* your turn is waiting: nothing to choose after a riichi: the drawn tile goes, the same way as when it is touched
 * (over the air: the table sends it by its one transmit path, with all its checks) */
static void auto_step(int n, int32_t id)
{
    const uint32_t wait = netmode && mjft4 ? 0 : AUTO_MS * 1600u / 1000u;    /* FT4: its slots do not wait */
    if (prompt || !mj_auto_now(&au, &g, HUMAN, acts, n, id, ic_tick_count(), wait)) return;
    submit_human(&acts[0]);
    mj_auto_n++;
}

static void cpu_step(void)
{
    int q, k, n;
    for (q = 1; q < 4; q++) {
        int s = (HUMAN + q) & 3;
        if (!(g.need >> s & 1) || (g.phase == MJ_PH_CALL && (g.got >> s & 1))) continue;
        mj_get_view(&g, s, &view);
        n = mj_legal(&g, s, acts, 64);
        if (n > 64) n = 64;
        k = mj_cpu_choose(&view, acts, n);
        switch (acts[k].type) {
        case MJ_A_RIICHI: set_msg(seat_name(s), "\330\260\301"); break;
        case MJ_A_PON: set_msg(seat_name(s), "\316\337\335"); break;
        case MJ_A_ANKAN: case MJ_A_KAKAN: case MJ_A_MINKAN: set_msg(seat_name(s), "\266\335"); break;
        case MJ_A_CHI: set_msg(seat_name(s), "\301\260"); break;
        default: break;
        }
        mj_submit(&g, s, &acts[k]);
        nacts = 0;
        if (mj_cpu_ms && acts[k].type != MJ_A_PASS) ic_sleep_ms(mj_cpu_ms);
        return;
    }
}

static void step_game(void)
{
    mj_auto_hand(&au, &g, HUMAN);
    if (netmode) {   /* over the air: the table decides who moves; only your own choices here */
        uint32_t left;
        uint16_t id;
        int n = netmode == 1 ? np.need_choice(&net, acts, 64, &left, &id) : 0;
        if (mj_chat && n > 0) mj_chat->left = (uint16_t)(left / 1000u);
        if (mj_waiting) {
            if (!n) { after_submit(); full = 1; }   /* decided by itself (time) */
            else auto_step(n, id);
            return;
        }
        if (n > 0) {
            nacts = n;
            mj_waiting = 1;
            au.at = ic_tick_count();
            if (g.phase == MJ_PH_CALL) open_prompt(0);
            else {
                hand_order();
                make_buttons();
                focus = drawn_slot >= 0 ? drawn_slot : ndisp - 1;
            }
        }
        return;
    }
    if (mj_waiting) { auto_step(nacts, -1); return; }
    if (g.phase == MJ_PH_HAND_OVER) {
        mj_hands++;
        screen = SC_RESULT;
        full = 1;
        save_game();
        ic_log_u32("mj.hand_over", g.result.type);
        return;
    }
    if (g.phase == MJ_PH_TURN && g.turn == HUMAN && (g.need & 1u << HUMAN)) {
        human_turn_start();
        return;
    }
    if (g.phase == MJ_PH_CALL && (g.need >> HUMAN & 1) && !(g.got >> HUMAN & 1)) {
        nacts = mj_legal(&g, HUMAN, acts, 64);
        if (nacts > 64) nacts = 64;
        mj_waiting = 1;
        open_prompt(0);
        ic_log_u32("mj.prompt", (uint32_t)npopt);
        return;
    }
    cpu_step();
}

static void activate_slot(int i)
{
    if (i < ndisp) {
        int a = discard_ok(disp[i], riichi_sel);
        if (a < 0) { set_msg("NOT", "ALLOWED"); return; }
        submit_human(&acts[a]);
        return;
    }
    i -= ndisp;
    if (i >= nbtn) return;
    if (btn_type[i] >= BT_AUTO_ON) { auto_toggle(); return; }
    if (btn_type[i] == MJ_A_RIICHI) { riichi_sel = !riichi_sel; return; }
    if (btn_type[i] == MJ_A_ANKAN) {
        int j, n = 0, last_k = -1;
        for (j = 0; j < nacts; j++) if (acts[j].type == MJ_A_ANKAN || acts[j].type == MJ_A_KAKAN) { n++; last_k = j; }
        if (n == 1) submit_human(&acts[last_k]);
        else if (n > 1) open_prompt(1);
        return;
    }
    {
        int j;
        for (j = 0; j < nacts; j++) if (acts[j].type == btn_type[i]) { submit_human(&acts[j]); return; }
    }
}

static void close_ui(void)
{
    want_close = 1;
    screen = SC_NONE;
}

static void finish_game(void)
{
    uint8_t rank[4];
    int32_t res[4];
    int i;
    mj_final(&g, rank, res);
    for (i = 0; i < 4; i++) mj_last_result[i] = res[i];
    add_hiscore(res[HUMAN], g.score[HUMAN]);
    ic_file_delete(SAVE_PATH);
    has_save = 0;
    mj_games_done++;
    ic_log_u32("mj.game_over", (uint32_t)res[HUMAN]);
}

/* ---- the table over the air ---- */
static void net_event(void *ctx, int e, int seat, const mj_action *a, const uint8_t *d)
{
    int i;
    (void)ctx;
    if (e == MJN_E_ACTION && a && seat >= 0 && seat != HUMAN) {
        switch (a->type) {
        case MJ_A_RIICHI: set_msg(seat_name(seat), "\330\260\301"); break;
        case MJ_A_PON: set_msg(seat_name(seat), "\316\337\335"); break;
        case MJ_A_ANKAN: case MJ_A_KAKAN: case MJ_A_MINKAN: set_msg(seat_name(seat), "\266\335"); break;
        case MJ_A_CHI: set_msg(seat_name(seat), "\301\260"); break;
        default: break;
        }
    } else if (e == MJN_E_HAND_END) {
        for (i = 0; i < 32; i++) mj_hd[i] = d[i];
        mj_hd_no = netmode == 2 && net.watching == 1 ? net.hand_no : (uint32_t)(g.hand_count - 1);
        mj_hd_n++;
        if (netmode == 1) {
            memcpy(&scratch, &g, sizeof g);
            mj_hands++;
            after_submit();
            screen = SC_RESULT;
            res_at = ic_tick_count();
            full = 1;
        }
    } else if (e == MJN_E_HAND_START) {
        if (netmode == 1) hu = net.seat;
        if (screen == SC_NET && !net_menu) { screen = SC_GAME; full = 1; }
    } else if (e == MJN_E_JOIN_REQ) {
        set_msg("REQ", net.req_call);    /* a station asks to join: NEW TABLE in the table's menu (EXIT) */
        if (screen == SC_NET) full = 1;
    } else if (e == MJN_E_REFUSED || (e == MJN_E_ABORT && seat == 'N')) {
        after_submit(); net_menu = 0; screen = SC_NET; full = 1;   /* not at this table / the host closed it */
        if (seat == 'N') set_msg("TABLE", "CLOSED");
    } else if (e == MJN_E_GAME_OVER) {
        if (netmode == 1) {
            uint8_t rank[4];
            int32_t res[4];
            mj_final(&g, rank, res);
            for (i = 0; i < 4; i++) mj_last_result[i] = res[i];
            mj_games_done++;
            screen = SC_FINAL;
            full = 1;
        }
    } else if (e == MJN_E_ABORT) set_msg("TABLE", "STOP");
    else if (e == MJN_E_OUT) { after_submit(); screen = SC_NET; full = 1; }   /* your record differs: the CPU plays your seat */
    else if (e == MJN_E_SUBST) { set_msg(seat_name(seat), "CPU"); full = 1; }
    else if (e == MJN_E_BACK) { set_msg(seat_name(seat), "BACK"); full = 1; }
}

/* the table's call sign: the radio's MY call sign (the owner's choice, 2026-12-18), up to
 * its first space ("JJ1BBY P" -> JJ1BBY); when MY is empty, call= in MAHJONG.SET. call_src: 1 MY,
 * 2 the setting, 0 none (NOCALL) */
static int call_src;
static const char *net_call(void)
{
    static char c[MJN_CALL + 1];
    char my[9];
    const char *s;
    int n = 0, i, k = ic_my_call(my);
    for (i = 0; i < k && n < MJN_CALL; i++) {
        char ch = my[i] >= 'a' && my[i] <= 'z' ? (char)(my[i] - 32) : my[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z'))) break;
        c[n++] = ch;
    }
    if (n) { c[n] = 0; call_src = 1; return c; }
    s = ic_setting_str("call");
    for (; s && *s && n < MJN_CALL; s++) {
        char ch = *s >= 'a' && *s <= 'z' ? (char)(*s - 32) : *s;
        if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z')) c[n++] = ch;
    }
    call_src = n ? 2 : 0;
    if (!n) return "NOCALL";
    c[n] = 0;
    return c;
}

static void net_start(int role)
{
    static const uint8_t ROLE[3] = {MJN_HOST, MJN_GUEST, MJN_WATCH};
    mj_rules r;
    mjn_link lk;
    struct ic_clock c;
    uint32_t b[8];
    uint8_t h[32];
    const char *call = net_call();
    int i;
    read_rules(&r);
    /* 128 random bits: what this radio has that the others do not (NOT a strong source yet) */
    ic_clock(&c);
    b[0] = ic_tick_count(); b[1] = (uint32_t)c.sec | (uint32_t)c.min << 8 | (uint32_t)c.hour << 16 | (uint32_t)c.day << 24;
    b[2] = ++seq; b[3] = (uint32_t)c.year << 8 | c.month; b[4] = touching; b[5] = msg_ver;
    b[6] = b[7] = 0;
    for (i = 0; call[i]; i++) b[6 + (i >> 2)] |= (uint32_t)(uint8_t)call[i] << (8 * (i & 3));
    mj_sha256((const uint8_t *)b, sizeof b, h);
    for (i = 0; call[i] && i < 6; i++) mjfm_call[i] = call[i];
    mjfm_call[i] = 0;
    if (mjft4) {                                 /* the FT4 table: its part MJFT4 is read by ui_ft4.c */
        np.init = ft4_net_init; np.poll = ft4_net_poll; np.need_choice = ft4_net_need_choice;
        np.choose = ft4_net_choose; np.start_now = ft4_net_start_now; np.new_table = ft4_net_new_table;
        np.waiting_for = ft4_net_waiting_for;
        np.init(&net, ROLE[role], 0, &g, &r, call, h, 0, net_event, 0);
        if (net.state == MJN_S_ABORT) { set_msg("NO", "MJFT4.ICP"); full = 1; memset(&np, 0, sizeof np); return; }
        memset(&g, 0, sizeof g);
        netmode = role == 2 ? 2 : 1;             /* 2: an onlooker (it hears the table from its start) */
        hu = 0;
        net_wait = -2;
        msg[0] = 0;
        full = 1;
        ic_log_u32("mj.ft4_start", (uint32_t)role);
        return;
    }
    mj_part_err = ic_part_load(IC_PART_MJNET);
    if (mj_part_err < 0) {                       /* MJNET.ICP missing or refused: no table */
        set_msg("NO", "MJNET.ICP");
        full = 1;
        ic_log_u32("mj.no_part", (uint32_t)mj_part_err);
        return;
    }
    mj_heap_left = ic_alloc_left();
    ic_log_u32("mj.heap_left", mj_heap_left);
    np.init = ic_part_fn(IC_PART_MJNET_MJN_INIT);
    np.poll = ic_part_fn(IC_PART_MJNET_MJN_POLL);
    np.need_choice = ic_part_fn(IC_PART_MJNET_MJN_NEED_CHOICE);
    np.choose = ic_part_fn(IC_PART_MJNET_MJN_CHOOSE);
    np.start_now = ic_part_fn(IC_PART_MJNET_MJN_START_NOW);
    np.new_table = ic_part_fn(IC_PART_MJNET_MJN_NEW_TABLE);
    np.waiting_for = ic_part_fn(IC_PART_MJNET_MJN_WAITING_FOR);
    mj_dvport_link(&lk);
    mj_chat = 0;
    np.init(&net, ROLE[role], &lk, &g, &r, call, h, (ic_setting_int("dvhands") ? MJN_O_WATCH_HANDS : 0) |
             (ic_setting_int("dvcallers") ? MJN_O_CALLERS_ONLY : 0), net_event, 0);
    mj_chat = ((mjcu *(*)(mjn *))ic_part_fn(IC_PART_MJNET_MJC_OPEN))(&net);
    memset(&g, 0, sizeof g);
    netmode = role == 2 ? 2 : 1;
    hu = 0;
    net_wait = -2;
    msg[0] = 0;
    full = 1;
    ic_log_u32("mj.net_start", (uint32_t)role);
}

static void net_leave(void)
{
    if (mjft4 && !net_bye && netmode && ft4_net_bye()) {   /* the end of the contact: my call sign first */
        net_bye = 1;
        net_menu = 0;
        screen = SC_NET;
        full = 1;
        return;
    }
    net_bye = 0;
    net_menu = 0;
    if (netmode) ic_log("mj.net_leave");
    netmode = 0;
    if (mjft4) ft4_net_stop();                   /* no more sending, T6 put back */
    memset(&np, 0, sizeof np);
    mj_chat = 0;
    ic_part_unload();
    mj_waiting = 0;
    prompt = 0;
    hu = 0;
    screen = SC_MENU;
    full = 1;
}

/* an onlooker without the wall: what it follows, in the game's places, so the game screen shows it */
static void watch_fill(void)
{
    const mjn_light *L = &net.light;
    int s, i, k;
    for (s = 0; s < 4; s++) {
        g.nriver[s] = L->nriver[s];
        memcpy(g.river[s], L->river[s], MJ_RIVER);
        memset(g.rflag[s], 0, MJ_RIVER);
        g.nmeld[s] = L->nmeld[s];
        for (i = 0; i < L->nmeld[s]; i++) {
            mj_meld *m = &g.meld[s][i];
            m->type = L->meld[s][i].type;
            m->n = m->type >= MJ_M_MINKAN ? 4 : 3;
            for (k = 0; k < 4; k++) m->tiles[k] = (uint8_t)(L->meld[s][i].kind * 4 + k);
            if (m->type == MJ_M_CHI || m->type == MJ_M_PON) { m->tiles[1] = L->meld[s][i].t1; m->tiles[2] = L->meld[s][i].t2; }
        }
        g.nhand[s] = 0;
        g.score[s] = L->score[s];
    }
    g.round_wind = L->round; g.kyoku = L->kyoku; g.dealer = L->dealer; g.honba = L->honba; g.sticks = L->sticks;
    g.phase = MJ_PH_TURN;
}

static void net_tick(void)
{
    int w, sig;
    np.poll(&net);
    mj_net_state = net.state | (uint32_t)net.watching << 8;
    mj_net_seat = net.seat;
    if (netmode == 2 && net.watching == 1) watch_fill();
    if (netmode == 2 && net.watching && screen == SC_NET) { screen = SC_GAME; full = 1; }
    net.hold = screen == SC_RESULT;
    if (screen == SC_RESULT && netmode == 1 && ic_tick_count() - res_at > 8u * 1600u) { screen = SC_GAME; full = 1; }
    w = np.waiting_for(&net);
    if (netmode == 1 && net.state == MJN_S_PLAY && w != net_wait) {
        net_wait = w;
        if (w >= 0 && w != HUMAN) set_msg("WAIT", station_name(net.call_of[w]));
        else if (w == HUMAN) { msg[0] = 0; msg_ver++; }
    }
    if (mj_dvport_err() != net_err) {    /* the radio refused to send (or sends again) */
        net_err = mj_dvport_err();
        if (net_err && screen == SC_GAME) set_msg("NO", "SEND");
        full = screen == SC_NET ? 1 : full;
    }
    sig = net.state << 8 | net.ncall << 4 | (net.next > 15 ? 15 : net.next);
    if (mjft4) {                                 /* another table on this frequency: the notice in the game */
        uint32_t f = ft4_net_sig();
        static uint8_t other_was, choice_was;
        uint8_t choice = (uint8_t)((f & 3) == 2 ? 1 : f >> 12 & 1 ? 2 : 0);
        if ((f >> 6 & 1) && !other_was && screen == SC_GAME) set_msg("OTHER", "TABLE");
        other_was = (uint8_t)(f >> 6 & 1);
        if (choice != choice_was) { choice_was = choice; if (choice) net_sel = 0; }   /* a choice shown: its first row */
        sig += (int)(f << 12);
    }
    if (screen == SC_NET && sig != net_sig) { net_sig = sig; full = 1; }
}

#define TWO_BANDS "CANNOT SEND: DUALWATCH OR SATELLITE IS ON"
static const char *const NETMENU[3] = {"HOST A TABLE", "JOIN A TABLE", "WATCH A TABLE"};
static const char *const NETSTATE[8] = {"LISTENING FOR A TABLE", "WAITING FOR 3 STATIONS", "ASKING TO JOIN",
                                        "SETTING UP", "PLAYING", "GAME OVER", "STOPPED", "THE CPU PLAYS YOUR SEAT"};
static void net_line(int y, const char *s, int scale, uint32_t c)
{
    text(40, y, s, scale, c);
}

static const char *const GAMEMENU[3] = {"BACK TO THE GAME", "NEW TABLE (STOP THIS)", "LEAVE THE TABLE"};

/* the FT4 table and other tables on this frequency: the host's choice
 * when every audio range is taken (6.9), a guest's or onlooker's pick of the tables calling (1: the screen is
 * drawn), else the notice line of another table heard (0) */
static void table_line(char *b, uint16_t tb, const char *call)
{
    char *p = put_s(b, "TABLE ");
    p = tb ? put_i(p, tb, 0) : put_s(p, "?");
    if (call && call[0]) { p = put_s(p, "  "); put_s(p, call); }
}

/* an audio range by its lowest tone (Hz above the radio's frequency): "  DF 1150" */
static void put_df(char *p, int region)
{
    p = put_s(p, "  DF ");
    put_i(p, (int)MJT_HZ(region, 0), 0);
}

static int draw_ft4_other(void)
{
    static const char *const HOLD[2] = {"LISTEN AGAIN", "CALL ANYWAY"};
    char b[48];                                  /* the notice's longest: 44 characters */
    uint16_t tb[4];
    const char *cl[4];
    uint8_t rg[4];
    int i, k;
    if (ft4_net_hold() == 2) {
        net_line(108, "ALL 3 AUDIO RANGES ARE IN USE HERE", 1, C_BAD);
        if (ft4_net_other(&tb[0], &cl[0])) { table_line(b, tb[0], cl[0]); net_line(122, b, 1, C_TEXT); }
        net_line(136, "MOVE THE RADIO 3 KHZ OR MORE, THEN LISTEN AGAIN", 1, C_SUB);
        for (i = 0; i < 2; i++) {
            int y = 156 + i * 36;
            if (i == net_sel) fill(60, y, 360, 30, IC_COL_SELECT);
            text(80, y + 8, HOLD[i], 2, i == net_sel ? 0xFF000000u : C_TEXT);
        }
        net_line(250, "PRESS: CHOOSE   EXIT: LEAVE THE TABLE", 1, C_SUB);
        return 1;
    }
    if ((k = ft4_net_tables(tb, cl, rg)) >= 2) {
        net_line(108, "TABLES CALLING: CHOOSE ONE", 1, C_FOCUS);
        for (i = 0; i < k; i++) {
            int y = 122 + i * 30;
            if (i == net_sel) fill(36, y, 408, 26, IC_COL_SELECT);
            table_line(b, tb[i], cl[i]);
            put_df(b + strlen(b), rg[i]);        /* 32 characters at most: 384 pixels */
            text(48, y + 6, b, 2, i == net_sel ? 0xFF000000u : C_TEXT);
        }
        net_line(250, "PRESS: CHOOSE   EXIT: LEAVE THE TABLE", 1, C_SUB);
        return 1;
    }
    if (ft4_net_other(&tb[0], &cl[0])) {
        char *p = put_s(b, "ANOTHER TABLE HEARD: ");
        table_line(p, tb[0], cl[0]);
        net_line(net.role == MJN_HOST && net.n_req && net.state >= MJN_S_SETUP ? 236 : 222, b, 1, C_BAD);
    }
    return 0;
}
/* why the last line did not go out (net_err), in words; n: only a number to show behind it */
static const char *net_why(int *n)
{
    *n = 0;
    if (net_err == MJ_E_FREQ) return "CANNOT SEND: TX IS NOT ON THE RX FREQUENCY (SPLIT, DUP)";
    if (net_err == IC_TX_E_MODE && !mjfm) return "CANNOT SEND: SET DV MODE, DATA TX AUTO, FAST DATA OFF, MY CALL";
    if (net_err == IC_TX_E_INHIBIT) return ic_ui_two_bands() ? TWO_BANDS : "CANNOT SEND: NOT ALLOWED BY THE RADIO";
    if (net_err == IC_TX_E_BUSY) return "NOT SENT: CHANNEL BUSY";
    *n = net_err;
    return "CANNOT SEND NOW, CODE ";
}

static void draw_net(void)
{
    char b[80], *p;
    int i, n;
    if (!netmode) {                              /* the radio: DV, FM or FT4 (the IC-7300: no DV) */
        mjft4 = ic_setting_int("ft4") != 0;
        mjfm = !mjft4 && (!ic_has("dv.read") || ic_setting_int("fm") != 0);
    }
    title(mjft4 ? "FT4 TABLE" : mjfm ? "FM TABLE" : "DV TABLE");
    p = put_s(b, "CALL ");
    put_s(p, net_call());
    if (!netmode) {
        for (i = 0; i < 3; i++) {
            int y = 34 + i * 40;
            if (i == net_sel) fill(60, y, 360, 34, IC_COL_SELECT);
            text(80, y + 9, NETMENU[i], 2, i == net_sel ? 0xFF000000u : i < 2 && !mj_dvport_ready() ? IC_COL_TEXT_SUB : C_TEXT);
        }
        net_line(170, b, 2, C_TEXT);
        if (net_sel == 3) fill(36, 196, 408, 16, IC_COL_SELECT);   /* the 4th row: DV, FM or FT4 (the owner's C2) */
        net_line(200, mjft4 ? "RADIO: FT4 (USB). SENDS WITH VOICE MEMORY T6"
                      : mjfm ? "RADIO: FM. SENDS WITH VOICE MEMORY T6" : "RADIO: DV MODE, DV DATA TX AUTO, MY CALL", 1,
                 net_sel == 3 ? 0xFF000000u : C_SUB);
        if (ic_ui_two_bands()) net_line(218, TWO_BANDS, 1, C_BAD);    /* before a table is opened (the IC-9700) */
        net_line(236, call_src == 1 ? "CALL: THE RADIO'S MY CALL SIGN"
                      : call_src == 2 ? "CALL: call= IN MAHJONG.SET (NO MY CALL SIGN)"
                                      : "SET MY CALL SIGN ON THE RADIO", 1, call_src ? C_SUB : C_BAD);
        net_line(250, "PRESS: CHOOSE   EXIT: BACK", 1, C_SUB);
        return;
    }
    net_line(34, b, 2, C_TEXT);
    p = put_s(b, netmode == 2 ? "WATCH" : net.role == MJN_HOST ? "HOST" : "GUEST");
    p = put_s(p, "  TABLE ");
    p = put_i(p, net.table, 0);
    if (mjft4 && ft4_net_region() >= 0) put_df(p, ft4_net_region());
    net_line(56, b, 2, C_SUB);
    net_line(80, mjft4 && ft4_net_hold() ? (ft4_net_hold() == 2 ? "WAITING FOR YOUR CHOICE" : "LISTENING FIRST")
                                          : NETSTATE[net.state < 8 ? net.state : 6], 2,
             net.state >= MJN_S_ABORT ? C_BAD : C_FOCUS);
    if (mjft4 && !net_bye && !net_menu && draw_ft4_other()) return;
    if (net_bye == 1) {
        net_line(108, "LEAVING: SENDING YOUR CALL SIGN", 2, C_FOCUS);
        net_line(250, "PLEASE WAIT (25 S AT MOST)", 1, C_SUB);
        return;
    }
    if (net.state == MJN_S_OUT) {
        net_line(108, "YOUR RECORD OF THE GAME DIFFERS FROM", 1, C_SUB);
        net_line(120, "THE OTHERS': YOU ARE OUT OF THIS GAME", 1, C_SUB);
        net_line(250, "EXIT: LEAVE THE TABLE", 1, C_SUB);
        return;
    }
    if (net_menu) {   /* from the game: back / a new table (the host) / leave */
        int k = net.role == MJN_HOST ? 3 : 2;
        for (i = 0; i < k; i++) {
            int y = 108 + i * 36;
            if (i == net_sel) fill(60, y, 360, 30, IC_COL_SELECT);
            text(80, y + 8, GAMEMENU[i == 1 && k == 2 ? 2 : i], 2, i == net_sel ? 0xFF000000u : C_TEXT);
        }
    } else if (net.state == MJN_S_IDLE && net.refused) {
        net_line(108, "THE GAME BEGAN WITHOUT THIS STATION", 1, C_SUB);
        net_line(120, "THE HOST HAS BEEN ASKED (REQ)", 1, C_SUB);
    } else {
        for (i = 0; i < net.ncall && i < 4; i++) net_line(108 + i * 22, station_name(i), 2, C_TEXT);
        if (net.state == MJN_S_SETUP) {
            p = put_s(b, "STEP ");
            p = put_i(p, net.next, 0);
            p = put_s(p, " / ");
            put_i(p, 1 + 2 * net.ncall, 0);
            net_line(200, b, 2, C_SUB);
        }
        if (net.role == MJN_HOST && net.state == MJN_S_RECRUIT && !(mjft4 && ft4_net_hold()))
            net_line(236, "PRESS: START NOW (CPU IN EMPTY SEATS)", 1, C_FOCUS);
    }
    if (net_err && netmode == 1) {   /* the radio refused the last line: under everything else (the
                                      * menu rows end at 210, REQ is 222); 200 while START NOW is shown
                                      * (no STEP, no menu, no REQ then) */
        p = put_s(b, net_why(&n));
        if (n) put_i(p, n, 0);
        net_line(net.role == MJN_HOST && net.state == MJN_S_RECRUIT ? 200 : 236, b, 1, C_BAD);
    }
    if (net.role == MJN_HOST && net.n_req && net.state >= MJN_S_SETUP) {
        p = put_s(b, "REQ ");
        put_s(p, net.req_call);
        net_line(222, b, 1, C_FOCUS);
    }
    net_line(250, net_menu ? "PRESS: CHOOSE   EXIT: LEAVE THE TABLE" : "EXIT: LEAVE THE TABLE", 1, C_SUB);
}

static void handle(uint32_t e)
{
    int type = (int)(e >> 24), x = (int)(e >> 12 & 0xFFF), y = (int)(e & 0xFFF), d = (int)(e & 0xFFFFFF) - 2048, i;
    uint16_t ft4_tb[4];                          /* the FT4 tables calling (SC_NET) */
    const char *ft4_cl[4];
    uint8_t ft4_rg[4];
    if (type == EV_TAP) ic_log_u32("mj.tap", (uint32_t)x << 16 | (uint32_t)y);
    if (type != EV_QUIT && chat_here()) {        /* the chat: its panel takes everything while open */
        chat_sync();
        if (mj_chat->open) { mj_chat->event(type, x, y, d); return; }
        if (type == EV_TAP && !prompt && mj_chat->hit(x, y)) { mj_chat->sel = 0; mj_chat->open = CH_PHRASE; full = 1; return; }
    }
    if (type == EV_MODE || (type == EV_TAP && (screen == SC_GAME || screen == SC_RESULT) &&
                            (half_view() ? (y >= HALF_TOP && y < HALF_TOP + 12) : y < 22))) {
        if (screen == SC_GAME || screen == SC_RESULT) { set_half(!half); full = 1; }
        return;
    }
    if (type == EV_TAP && screen == SC_GAME && half_view() && y >= HALF_TOP + 12 && y < HAND_Y_HALF - 2) {
        int q;
        for (q = 0; q < 4; q++)
            if (y >= row_y(q) - 1 && y < row_y(q) + 19 && row_hidden(q)) { set_half(0); full = 1; return; }
    }
    if (type == EV_QUIT) {                    /* the launcher: close from any screen, as EXIT would at the end */
        if (screen == SC_RULES) ic_settings_save();
        if (netmode || screen == SC_NET) { net_bye = 2; net_leave(); }   /* closing: no waiting */
        else if (screen == SC_GAME || screen == SC_RESULT) save_game();
        close_ui();
        return;
    }
    if (type == EV_EXIT && net_bye == 1) return;   /* FT4 leaving: the call sign goes out first (25 s at most) */
    if (type == EV_EXIT) {
        if (screen == SC_RULES) { ic_settings_save(); screen = SC_MENU; full = 1; return; }
        if (screen == SC_SCORES) { screen = SC_MENU; full = 1; return; }
        if (netmode == 1 && (screen == SC_GAME || screen == SC_RESULT) && net.state == MJN_S_PLAY) {
            net_menu = 1; net_sel = 0; screen = SC_NET; full = 1; return;   /* the table's menu */
        }
        if (netmode || screen == SC_NET) { net_leave(); return; }   /* leave the table (the CPU takes the seat) */
        if (screen == SC_GAME || screen == SC_RESULT) save_game();
        close_ui();
        return;
    }
    switch (screen) {
    case SC_MENU:
        if (type == EV_TURN) {
            menu_sel = (menu_sel + (d > 0 ? 1 : 4)) % 5;
            if (!has_save && !menu_sel) menu_sel = d > 0 ? 1 : 4;
            full = 1;
        }
        if (type == EV_TAP) for (i = 0; i < 5; i++) if (y >= 34 + i * 40 && y < 68 + i * 40) { menu_sel = i; type = EV_PRESS; }
        if (type == EV_PRESS) {
            if (menu_sel == 0 && has_save && load_game(&g)) screen = SC_GAME;
            else if (menu_sel == 1) { new_game(); screen = SC_GAME; save_game(); }
            else if (menu_sel == 2) { screen = SC_RULES; rules_sel = 0; }
            else if (menu_sel == 3) screen = SC_SCORES;
            else if (menu_sel == 4) { screen = SC_NET; net_sel = 0; }
            mj_waiting = 0;
            prompt = 0;
            msg[0] = 0;
            full = 1;
        }
        break;
    case SC_RULES:
        if (type == EV_TURN) { rules_sel = (rules_sel + (d > 0 ? 1 : 7)) & 7; full = 1; }
        if (type == EV_TAP) for (i = 0; i < 8; i++) if (y >= 28 + i * 26 && y < 52 + i * 26) { rules_sel = i; type = EV_PRESS; }
        if (type == EV_PRESS) {
            ic_setting_set(RULE_KEY[rules_sel], ic_setting_int(RULE_KEY[rules_sel]) ? "false" : "true");
            full = 1;
        }
        break;
    case SC_SCORES:
        if (type == EV_PRESS || type == EV_TAP) { screen = SC_MENU; full = 1; }
        break;
    case SC_NET:
        if (net_bye == 1) break;                 /* leaving: only EXIT (above) */
        if (!netmode) {
            int rows = 4;                            /* HOST, JOIN, WATCH, the radio */
            if (type == EV_TURN) { net_sel = (net_sel + (d > 0 ? 1 : rows - 1)) % rows; full = 1; }
            if (type == EV_TAP) for (i = 0; i < rows; i++) if (i < 3 ? y >= 34 + i * 40 && y < 68 + i * 40 : y >= 192 && y < 216) { net_sel = i; type = EV_PRESS; }
            if (type == EV_PRESS && net_sel == 3) {   /* the radio line: DV -> FM -> FT4 -> DV (the IC-7300: FM <-> FT4),
                                                        * kept in MAHJONG.SET (fm, ft4) */
                if (mjft4) { ic_setting_set("ft4", "false"); ic_setting_set("fm", ic_has("dv.read") ? "false" : "true"); }
                else if (mjfm || !ic_has("dv.read")) ic_setting_set("ft4", "true");
                else ic_setting_set("fm", "true");
                ic_settings_save();
                full = 1;
            } else if (type == EV_PRESS && (net_sel == 2 || mj_dvport_ready())) net_start(net_sel);   /* no sending yet: WATCH only */
        } else if (net_menu) {
            int k = net.role == MJN_HOST ? 3 : 2, c;
            if (type == EV_TURN) { net_sel = (net_sel + (d > 0 ? 1 : k - 1)) % k; full = 1; }
            if (type == EV_TAP) for (i = 0; i < k; i++) if (y >= 108 + i * 36 && y < 138 + i * 36) { net_sel = i; type = EV_PRESS; }
            if (type != EV_PRESS) break;
            c = net_sel == 1 && k == 2 ? 2 : net_sel;
            net_menu = 0;
            if (c == 0) screen = SC_GAME;
            else if (c == 1) { np.new_table(&net); hu = 0; after_submit(); ic_log("mj.new_table"); }
            else { net_leave(); return; }
            full = 1;
        } else if (mjft4 && (ft4_net_hold() == 2 || ft4_net_tables(ft4_tb, ft4_cl, ft4_rg) >= 2)) {
            int k = ft4_net_hold() == 2 ? 2 : ft4_net_tables(ft4_tb, ft4_cl, ft4_rg);
            if (net_sel >= k) net_sel = 0;
            if (type == EV_TURN) { net_sel = (net_sel + (d > 0 ? 1 : k - 1)) % k; full = 1; }
            if (type == EV_TAP) for (i = 0; i < k; i++)
                if (k == 2 && ft4_net_hold() == 2 ? y >= 156 + i * 36 && y < 186 + i * 36 : y >= 122 + i * 30 && y < 148 + i * 30) {
                    net_sel = i; type = EV_PRESS;
                }
            if (type != EV_PRESS) break;
            if (ft4_net_hold() == 2) { ft4_net_go(net_sel == 0); ic_log_u32("mj.ft4_go", (uint32_t)net_sel); }
            else { ft4_net_pick(net_sel); ic_log_u32("mj.ft4_pick", (uint32_t)net_sel); }
            net_sel = 0;
            full = 1;
        } else if (type == EV_PRESS && net.role == MJN_HOST && net.state == MJN_S_RECRUIT && !(mjft4 && ft4_net_hold())) {
            np.start_now(&net);   /* the stations heard so far; the CPU takes the empty seats */
            ic_log_u32("mj.start_now", net.ncall);
        }
        break;
    case SC_RESULT:
        if ((type == EV_PRESS || type == EV_TAP) && netmode) { screen = SC_GAME; full = 1; break; }
        if (type == EV_PRESS || type == EV_TAP) {
            mj_next_hand(&g);
            if (g.phase == MJ_PH_GAME_OVER) { finish_game(); screen = SC_FINAL; }
            else { screen = SC_GAME; save_game(); msg[0] = 0; msg_ver++; }
            full = 1;
        }
        break;
    case SC_FINAL:
        if (type == EV_PRESS || type == EV_TAP) { net_leave(); if (!net_bye) { screen = SC_MENU; menu_sel = 1; } full = 1; }
        break;
    case SC_GAME:
        if (netmode == 2 && type == EV_TURN) { hu = (hu + (d > 0 ? 1 : 3)) & 3; full = 1; break; }   /* the onlooker: whose hand */
        if (type == EV_TAP && !prompt && nbtn == 1 && btn_type[0] >= BT_AUTO_ON && x >= (half_view() ? hbtn_x(0) : btn_x(0))
            && x < (half_view() ? hbtn_x(0) : btn_x(0)) + btn_wide(btn_type[0], half_view()) && y >= (half_view() ? HAND_Y_HALF : BTN_Y)
            && y < (half_view() ? HAND_Y_HALF + HB_H + 2 : BTN_Y + BTN_H)) { auto_toggle(); break; }    /* at any time */
        if (!mj_waiting) break;
        au.at = ic_tick_count();
        if (prompt) {
            int old = prompt_focus;
            if (type == EV_TURN) prompt_focus = (prompt_focus + (d > 0 ? 1 : npopt - 1)) % npopt;
            if (type == EV_TAP)
                for (i = 0; i < npopt; i++) {
                    int bx, by;
                    popt_rect(i, &bx, &by);
                    if (x >= bx && x < bx + popt_bw(i) && y >= by && y < by + popt_bh()) { prompt_focus = i; type = EV_PRESS; }
                }
            if (type == EV_PRESS) {
                if (prompt_kan && popt[prompt_focus].type == MJ_A_PASS) { prompt = 0; full = 1; break; }
                submit_human(&popt[prompt_focus]);
            }
            if (prompt && type == EV_TURN) draw_prompt_focus(old);
            else if (prompt) draw_prompt();
            break;
        }
        if (type == EV_TURN && ndisp + nbtn > 0) {
            int n = ndisp + nbtn;
            focus = (focus + (d > 0 ? 1 : n - 1)) % n;
        }
        if (type == EV_TAP) {
            for (i = 0; i < ndisp; i++)
                if (x >= slot_x(i) && x < slot_x(i) + slot_w() && y >= slot_y() && y < slot_y() + slot_h()) { focus = i; type = EV_PRESS; }
            for (i = 0; i < nbtn; i++) {
                int bx = half_view() ? hbtn_x(i) : btn_x(i), by = half_view() ? HAND_Y_HALF : BTN_Y;
                int bw = btn_wide(btn_type[i], half_view()), bh = half_view() ? HB_H + 2 : BTN_H;
                if (x >= bx && x < bx + bw && y >= by && y < by + bh) { focus = ndisp + i; type = EV_PRESS; }
            }
        }
        if (type == EV_PRESS) activate_slot(focus);
        break;
    default: break;
    }
}

static void worker(void *arg)
{
    uint32_t e;
    (void)arg;
    ic_settings_load();
    half = ic_setting_int("half") != 0;
    mj_tiles_ok = (uint32_t)load_tiles();
    load_hiscores();
    has_save = load_game(&scratch);
    ic_log_u32("mj.tiles", mj_tiles_ok);
    ic_log_u32("mj.save", (uint32_t)has_save);
    ready = 1;
    ic_log("mj.ready");
    for (;;) {
        if (ic_module_stopping()) {
            if (!netmode && (screen == SC_GAME || screen == SC_RESULT)) save_game();
            mj_fmport_work(0);                   /* T6 back */
            ic_log("mj.worker_done");
            return;
        }
        if (open_req) {
            open_req = 0;
            screen = SC_MENU;
            menu_sel = has_save ? 0 : 1;
            full = 1;
            mj_waiting = 0;
            prompt = 0;
        }
        if (!mj_ui_on || ic_launcher_open()) { ic_sleep_ms(50); continue; }
        if (ic_launcher_epoch() != epoch) { epoch = ic_launcher_epoch(); full = 1; }
        if (mj_force_screen) { screen = (int)mj_force_screen; mj_force_screen = 0; full = 1; res_at = ic_tick_count(); }   /* tests */
        if (mj_redraw) { mj_redraw = 0; full = 1; }
        mj_fmport_work(netmode && mjfm);
        mj_ft4_work();                           /* the FT4 table's receiver (ui_ft4.c) */
        if (net_bye == 1 && ft4_net_bye_done()) { net_bye = 2; net_leave(); }   /* my call sign is out: leave */
        if (netmode) net_tick();
        if (screen == SC_NET && ic_ui_two_bands() != two_was) { two_was = ic_ui_two_bands(); full = 1; }   /* TWO_BANDS */
        if (ic_tick_count() - log_at > 3200u) { log_at = ic_tick_count(); mj_dvport_log(); }   /* received lines to SD */
        while (pop(&e)) handle(e);
        if (screen == SC_GAME) step_game();
        if (screen != SC_NONE) render();
        mj_screen = (uint32_t)screen;
        mj_prompt_on = (uint32_t)(screen == SC_GAME && prompt);
        ic_sleep_ms(20);
    }
}
