/* SPDX-License-Identifier: MIT */
/* The chat's screens: the last line on the table, the box of set
 * phrases with the person's own three, the keyboard. In the part MJNET, drawn with ui_main.c's
 * helpers (mj_ui.h); everything runs in the module's worker thread. */
#include <string.h>
#include "ic705.h"
#include "ic705_ui.h"
#include "mj_ui.h"
#include "mj_chat.h"

static mjcu u;

#define OWN_PATH "C:\\IC-705\\MJCHAT.BIN"   /* "MJC1", the three phrases, a sum of the bytes before */
#define OWN_BYTES (4 + 3 * (MJC_TEXT + 1) + 1)

#define CR_X 284                         /* on the result screen: under the yaku, at the right */
#define CR_Y 208
#define CR_W 192
#define CR_H 48
#define CB_W 266                         /* the line on the table, between the two rivers */
#define CB_H 19
#define KB_TOP 58
#define KB_BOT 232
#define KEY_DEL 1
#define C_LINE 0xFF07281Au
#define C_WATCH 0xFF70C8FFu
#define C_OWN 0xFF5A4A20u
#define C_OWN_EDGE 0xFFD8B860u

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

/* ---- the person's own phrases on the SD card ---- */
static uint8_t own_sum(const uint8_t *b)
{
    uint32_t s = 0x5A;
    int i;
    for (i = 0; i < OWN_BYTES - 1; i++) s = s * 31u + b[i];
    return (uint8_t)(s ^ s >> 8);
}

static void own_load(void)
{
    uint8_t b[OWN_BYTES];
    int h = ic_file_open(OWN_PATH, 0), n, i;
    if (h < 0) return;                       /* none yet */
    n = ic_file_read(h, b, sizeof b);
    ic_file_close(h);
    if (n != OWN_BYTES || memcmp(b, "MJC1", 4) || own_sum(b) != b[OWN_BYTES - 1]) { ic_log("mj.chat_file_bad"); return; }
    for (i = 0; i < 3; i++) { memcpy(u.own[i], b + 4 + i * (MJC_TEXT + 1), MJC_TEXT); u.own[i][MJC_TEXT] = 0; }
}

static void own_save(void)
{
    uint8_t b[OWN_BYTES];
    int h, ok;
    memcpy(b, "MJC1", 4);
    memcpy(b + 4, u.own, 3 * (MJC_TEXT + 1));
    b[OWN_BYTES - 1] = own_sum(b);
    ic_file_delete(OWN_PATH);
    h = ic_file_open(OWN_PATH, 1);
    ok = h >= 0 && ic_file_write(h, b, sizeof b) == (int)sizeof b;
    if (h >= 0) ic_file_close(h);
    ic_log(ok ? "mj.chat_saved" : "mj.chat_not_saved");
}

/* ---- the line ---- */
static int line_x(void) { return u.where == MJC_ON_FINAL ? 8 : 112; }
static int line_y(void) { return u.where == MJC_ON_FINAL ? 246 : 94; }

static void draw(void)
{
    const mjc *c = &u.c;
    int mine = c->kind >= MJC_MINE, wait = c->kind == MJC_MINE || c->kind == MJC_MINE_FAILED;
    uint32_t nc = c->kind == MJC_ONLOOKER ? C_WATCH : C_FOCUS, tc = wait ? C_SUB : C_TEXT;
    const char *name = c->kind == MJC_MINE_FAILED ? "NOT SENT" : mine ? "YOU" : c->name[0] ? c->name : seat_name(c->seat);
    if (c->kind == MJC_MINE_FAILED) nc = C_BAD;
    if (u.where == MJC_ON_RESULT) {
        fill(CR_X - 4, CR_Y - 4, CR_W + 8, CR_H, C_LINE);
        frame2(CR_X - 4, CR_Y - 4, CR_W + 8, CR_H, 0xFF2F6B4Cu);
        if (!c->text[0]) { text(CR_X + 4, CR_Y + 14, "TOUCH TO CHAT", 1, C_SUB); return; }
        text(CR_X + 2, CR_Y + 3, name, 1, nc);
        if (c->kind == MJC_MINE) text(CR_X + 130, CR_Y + 3, "WAITING", 1, C_SUB);
        text(CR_X + 2, CR_Y + 20, c->text, 2, tc);
    } else {
        int x = line_x(), y = line_y();
        fill(x, y, CB_W, CB_H, C_LINE);
        if (!c->text[0]) { text(x + (CB_W - 78) / 2, y + 6, "TOUCH TO CHAT", 1, 0xFF5F8F78u); return; }
        text(x + 6, y + 6, name, 1, nc);
        text(x + 6 + text_w(name, 1) + 8, y + 2, c->text, 2, tc);
    }
}

static int hit(int x, int y)
{
    if (u.where == MJC_ON_RESULT) return x >= CR_X - 4 && y >= CR_Y - 4 && y < CR_Y + CR_H;
    return x >= line_x() && x < line_x() + CB_W && y >= line_y() - 6 && y < line_y() + CB_H + 6;
}

/* ---- the panel ---- */
/* what the game does behind the keyboard: my turn (the seconds left), or whom it waits for */
static void head(void)
{
    char b[32], *p;
    if (u.open <= CH_PHRASE) return;
    if (u.slot) {
        fill(0, 0, 480, 22, C_OWN);
        put_i(put_s(b, "MY PHRASE "), u.slot, 0);
        raw_text(6, 4, b, 2, C_TEXT);
        return;
    }
    fill(0, 0, 480, 22, u.turn ? 0xFF6A5A00u : C_BAR);
    if (u.turn) { p = put_s(b, "YOUR TURN "); put_i(p, u.left, 0); }
    else put_s(b, u.where == MJC_ON_GAME ? u.msg : u.where == MJC_ON_RESULT ? "HAND OVER" : "GAME OVER");
    raw_text(6, 4, b, 2, u.turn ? C_FOCUS : C_SUB);
}

static const char *const ABC_ROWS[4] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL\001", "ZXCVBNM.!?"};
/* by columns: a ka sa ta na ha ma ya ra wa; ya's empty places hold the marks, wa's: wo n - DEL */
static const uint8_t KANA_COLS[10][5] = {
    {0xB1, 0xB2, 0xB3, 0xB4, 0xB5}, {0xB6, 0xB7, 0xB8, 0xB9, 0xBA}, {0xBB, 0xBC, 0xBD, 0xBE, 0xBF}, {0xC0, 0xC1, 0xC2, 0xC3, 0xC4},
    {0xC5, 0xC6, 0xC7, 0xC8, 0xC9}, {0xCA, 0xCB, 0xCC, 0xCD, 0xCE}, {0xCF, 0xD0, 0xD1, 0xD2, 0xD3}, {0xD4, 0xDE, 0xD5, 0xDF, 0xD6},
    {0xD7, 0xD8, 0xD9, 0xDA, 0xDB}, {0xDC, 0xA6, 0xDD, 0xB0, KEY_DEL}};
static const int16_t KB_BX[5][2] = {{4, 84}, {94, 84}, {184, 84}, {274, 94}, {374, 102}};
static int kb_rows(void) { return u.open == CH_KANA ? 5 : 4; }
static int kb_pitch(void) { return u.open == CH_KANA ? 34 : 42; }
static int kb_code(int r, int c) { return u.open == CH_KANA ? KANA_COLS[c][r] : (uint8_t)ABC_ROWS[r][c]; }
static const char *kb_word(int i)
{
    if (i == 0) return "BACK";
    if (i == 1) return u.open == CH_KANA ? "ABC" : "\266\305";
    if (i == 2) return u.open == CH_KANA ? "\272\323\274\336" : "CLR";   /* small letter: the last kana small or large */
    return i == 3 ? "SPACE" : u.slot ? "SAVE" : "SEND";
}

static void draw_input(void)
{
    int n = slen(u.in);
    char b[8], *p;
    fill(0, 24, 480, 30, 0xFF000000u);
    frame2(0, 24, 480, 30, C_BTN_EDGE);
    text(8, 32, u.in, 2, C_TEXT);
    if (n < MJC_TEXT) fill(8 + (n ? text_w(u.in, 2) + 3 : 0), 47, 11, 2, C_FOCUS);
    p = put_i(b, n, 0); *p++ = '/'; put_i(p, MJC_TEXT, 0);
    text(440, 36, b, 1, n < MJC_TEXT ? C_SUB : C_BAD);
}

/* the box's 16 places: 9 set phrases, 3 of the person's own, BACK EDIT KANA ABC */
static void place(int i, int *x, int *y, int *w)
{
    *x = i < 12 ? 34 + (i % 3) * 140 : 34 + (i - 12) * 105;
    *y = i < 12 ? 62 + (i / 3) * 32 : 194;
    *w = i < 12 ? 132 : 97;
}

static void draw_box(void)
{
    static const char *const W[4] = {"BACK", "EDIT", "\266\305", "ABC"};
    int i, x, y, w;
    fill(20, 40, 440, 186, C_BOX);
    frame2(20, 40, 440, 186, C_BTN_EDGE);
    text(34, 48, u.edit ? "TOUCH THE ONE TO CHANGE" : "CHAT: TOUCH ONE TO SEND IT", 1, u.edit ? C_FOCUS : C_SUB);
    for (i = 0; i < 16; i++) {
        place(i, &x, &y, &w);
        if (i >= 9 && i < 12) {
            const char *q = u.own[i - 9];
            rec(x, y, w, 26);
            ic_gfx_rrect((uint32_t)x, (uint32_t)y, (uint32_t)w, 26, 4, C_OWN, C_OWN, u.edit ? C_FOCUS : C_OWN_EDGE);
            if (!q[0]) raw_text(x + 24, y + 10, "+ TOUCH TO SET", 1, 0xFFD8C890u);
            else {
                int sc = text_w(q, 2) <= 122 ? 2 : 1;
                raw_text(x + (w - text_w(q, sc)) / 2, y + (sc == 2 ? 6 : 9), q, sc, C_TEXT);
            }
            if (i == u.sel) frame2(x - 3, y - 3, w + 6, 32, C_FOCUS);
        } else {
            button(x, y, w, 26, i < 9 ? mjc_phrase[i] : W[i - 12], i == u.sel);
            if (i < 9 && u.edit) ic_gfx_dim((uint32_t)x, (uint32_t)y, (uint32_t)w, 26, 150);
        }
    }
}

static void panel(void)
{
    int i, r, c;
    if (mj_rec) mj_nrects = 0;               /* tests: the panel's boxes only */
    if (u.open == CH_PHRASE) { draw_box(); return; }
    fill(0, 0, 480, 272, C_BOX);
    rec(0, 0, 480, 22);                      /* here, not in head(): it draws again as the seconds go */
    head();
    draw_input();
    for (r = 0; r < kb_rows(); r++)
        for (c = 0; c < 10; c++) {
            int k = kb_code(r, c);
            char s[2] = {(char)k, 0};
            button(6 + c * 47, KB_TOP + r * kb_pitch(), 44, kb_pitch() - 4, k == KEY_DEL ? "DEL" : s, 0);
        }
    for (i = 0; i < 5; i++) button(KB_BX[i][0], KB_BOT, KB_BX[i][1], 36, kb_word(i), i == 4 && u.in[0]);
}

static void open_as(int how) { u.open = (uint8_t)how; u.redraw = 1; }
static void leave(void)                      /* a phrase being written: back to the box, else to the game */
{
    int how = CH_OFF;
    if (u.slot) { memcpy(u.in, u.keep, sizeof u.in); u.slot = 0; how = CH_PHRASE; }
    u.edit = 0;
    open_as(how);
}
static void shut(void) { leave(); u.open = CH_OFF; }
static void say(const char *s)
{
    mjc_say(&u.c, s);
    ic_log_u32("mj.chat_say", u.c.n_say);
    open_as(CH_OFF);
}

static int small_kana(int k)                 /* a..o, ya yu yo, tsu: small <-> large */
{
    if (k >= 0xB1 && k <= 0xB5) return k - 0xB1 + 0xA7;
    if (k >= 0xA7 && k <= 0xAB) return k - 0xA7 + 0xB1;
    if (k >= 0xD4 && k <= 0xD6) return k - 0xD4 + 0xAC;
    if (k >= 0xAC && k <= 0xAE) return k - 0xAC + 0xD4;
    return k == 0xC2 ? 0xAF : k == 0xAF ? 0xC2 : k;
}

static void box_event(int type, int x, int y, int d)
{
    int i, at = -1;
    if (type == EV_TURN) { u.sel = (uint8_t)((u.sel + (d > 0 ? 1 : 15)) % 16); draw_box(); return; }
    if (type == EV_PRESS) at = u.sel;
    if (type == EV_TAP)
        for (i = 0; i < 16; i++) {
            int bx, by, bw;
            place(i, &bx, &by, &bw);
            if (x >= bx && x < bx + bw && y >= by && y < by + 28) at = i;
        }
    if (at < 0) return;
    if (at < 9) { if (!u.edit) say(mjc_phrase[at]); return; }
    if (at < 12) {
        if (!u.edit && u.own[at - 9][0]) { say(u.own[at - 9]); return; }
        memcpy(u.keep, u.in, sizeof u.keep);     /* write it (an empty one at once) */
        memcpy(u.in, u.own[at - 9], sizeof u.in);
        u.slot = (uint8_t)(at - 8);
        u.edit = 0;
        open_as(CH_KANA);
        return;
    }
    if (at == 13) { u.edit = !u.edit; draw_box(); return; }
    u.edit = 0;
    open_as(at == 12 ? CH_OFF : at == 14 ? CH_KANA : CH_ABC);
}

static void event(int type, int x, int y, int d)
{
    int i, n = slen(u.in);
    if (type == EV_EXIT) { leave(); return; }
    if (u.open == CH_PHRASE) { box_event(type, x, y, d); return; }
    if (type != EV_TAP) return;
    if (y >= KB_BOT - 2) {
        for (i = 0; i < 5 && !(x >= KB_BX[i][0] && x < KB_BX[i][0] + KB_BX[i][1]); i++) ;
        if (i == 0) { leave(); return; }
        if (i == 1) { open_as(u.open == CH_KANA ? CH_ABC : CH_KANA); return; }
        if (i == 2 && u.open == CH_ABC) u.in[0] = 0;
        if (i == 2 && u.open == CH_KANA && n) u.in[n - 1] = (char)small_kana((uint8_t)u.in[n - 1]);
        if (i == 3 && n && n < MJC_TEXT) { u.in[n] = ' '; u.in[n + 1] = 0; }
        if (i == 4 && u.slot) {                  /* empty: the place is cleared */
            memcpy(u.own[u.slot - 1], u.in, sizeof u.in);
            own_save();
            leave();
            return;
        }
        if (i == 4 && n) { say(u.in); u.in[0] = 0; return; }
    } else if (y >= KB_TOP && x >= 6) {
        int r = (y - KB_TOP) / kb_pitch(), c = (x - 6) / 47, k;
        if (r >= kb_rows() || c > 9) return;
        k = kb_code(r, c);
        if (k == KEY_DEL) { if (n) u.in[n - 1] = 0; }
        else if (n < MJC_TEXT) { u.in[n] = (char)k; u.in[n + 1] = 0; }
    }
    if ((n > 0) != (u.in[0] != 0)) u.redraw = 1;   /* SEND's frame */
    else draw_input();
}

mjcu *mjc_open(mjn *n)
{
    memset(&u, 0, sizeof u);
    u.draw = draw; u.panel = panel; u.head = head; u.event = event; u.hit = hit; u.close = shut;
    u.msg = "";
    own_load();
    mjc_init(&u.c, n);
    return &u;
}
