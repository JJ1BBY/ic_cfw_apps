/* Core: the screens of the in-CFW firmware updater (MIT, see core/LICENSE): the DATs in the radio's folder, the check of
 * the chosen one, what will be written where, and [YES] held for a second. Before the list, as in the radio's own update: a yellow notice, and the question
 * whether to save the settings to the card, which the firmware's own save does.
 * The work is done by fw_update.c on its worker; nothing here writes the flash.
 *
 * All of it runs in ui.tick: the launcher's touch and key hooks only leave here what happened (ic__fu_touch, ic__fu_key).
 * The input is grabbed while a screen is up. As on the radio: a list row acts when the finger leaves it, a button
 * when it is pressed, EXIT and the back mark go back one screen, MENU, QUICK, FUNCTION and AUTOTUNE close all. */
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"
#include "fw_update.h"
#include "fw_text.h"
#ifdef IC_LOADER_SETUP
#include "loader_write.h"
#endif

#ifdef IC_FW_UPDATE

#define ROWS        4u
#define YES_X       175u
#define NO_X        300u
#define BTN_Y       220u
#define BTN_W       115u
#define BTN_H       43u
#define HOLD_YES_MS 1000u
#define BAR_W       294u
#define KEEP_X      113u                         /* the loader's two choices, on the confirmation */
#define NEW_X       241u
#define CHOICE_Y    121u
#define CHOICE_W    110u
#define CHOICE_H    25u
#define LOADER_MS   30000u                       /* how long "the loader was written" stays */
#define DLG_BTN_Y   171u                         /* the buttons of ic_ui_dialog */
#define TAKE_MS     5000u
#define COL_NOTICE  0xFFFFFF00u                  /* the radio's own notices: black and red on yellow */
#define COL_RED     0xFFFF0000u

extern volatile int32_t ic__sd_loaded;
extern volatile uint32_t ic__loader_busy, ic__overlay_locked;
int ic__overlay_ready(void);
void ic__launcher_screen(void);                  /* launcher.c: the whole screen and the input are ours */
void ic__launcher_screen_off(void);
void ic__launcher_banner(const char *what, const char *name, const char *detail, const char *extra);
void ic__text_drop(void);
void ic__text_tick(void);
void ic__ov_tick(void);                          /* overlay.c: what it does at every ui.tick */
uint32_t ic__dial_count(int which);

/* the screen that is up; the tests read it */
enum { S_OFF, S_READING, S_LIST, S_CHECKING, S_ASK, S_SAYS, S_PREPARING, S_NOTICE, S_SAVE, S_SAVING, S_LOADER };
volatile uint32_t ic__fu_screen, ic__fu_page;

volatile uint32_t ic__fu_asked;                  /* FW UPDATE was chosen */
volatile uint32_t ic__fu_save_step;              /* the settings: 1 the SD task is wanted, 2 free space, 3 the save */
static uint32_t save_ms, not_saved;
static volatile uint32_t key;
static volatile uint32_t finger, finger_x, finger_y, finger_ms, pressed, let_go;
static uint32_t file, row, yes, yes_ms, bar, stage, last_ms, text_ms, dial_last;    /* row: the one touched + 1 */
#ifdef IC_LOADER_SETUP
static uint32_t loader_ms;                       /* since when S_LOADER is up */
#endif

static uint32_t now_ms(void) { return *(volatile uint32_t *)IC_MS_COUNTER; }

/* ---------------------------------------------------------------- drawing --------------------- */
static uint32_t len(const char *s) { uint32_t n = 0; while (s[n]) n++; return n; }
static char *put(char *to, const char *s) { while (*s) *to++ = *s++; *to = 0; return to; }

static void text(int x, int y, const char *s, int size, uint32_t argb, int align)
{
    text_ms = now_ms();
    ic_text_sjis(x, y, s, (int)len(s), size, argb, align);
}

static void begin(void)
{
    ic__launcher_screen();
    ic__text_drop();                             /* the last screen's text still queued would land on this one */
}

static void end(void)
{
    ic_overlay_window(0, IC_SCREEN_H);
    ic_overlay_show(1);
    ic__overlay_locked = 1;
}

static uint32_t pages(void) { return ic__fu_count ? (ic__fu_count + ROWS - 1u) / ROWS : 1u; }

static void title(const char *t, int page)
{
    ic_ui_panel();
    ic_ui_title("", 0);
    text(206, 4, t, 14, IC_COL_TEXT, IC_TEXT_CENTRE);
    if (page && ic__fu_count) {
        char s[8], *p = s;
        uint32_t v[2] = {ic__fu_page + 1u, pages()};
        for (uint32_t i = 0; i < 2u; i++) {
            if (i) *p++ = '/';
            if (v[i] > 9u) *p++ = (char)('0' + v[i] / 10u);
            *p++ = (char)('0' + v[i] % 10u);
        }
        *p = 0;
        text(469, 4, s, 14, IC_COL_TEXT, IC_TEXT_RIGHT);
    }
}

/* "14.8 MB" (of 1024 x 1024, as a PC shows it) */
static void size_text(char *s, uint32_t bytes)
{
    uint32_t t = (bytes / 1024u * 10u + 512u) / 1024u, on = 0;
    for (uint32_t d = 10000u; d >= 10u; d /= 10u)
        if (t / d % 10u || on || d == 10u) { *s++ = (char)('0' + t / d % 10u); on = 1; }
    *s++ = '.';
    *s++ = (char)('0' + t % 10u);
    put(s, " MB");
}

/* the name, cut to `max` letters (a string is drawn at most 240 dots wide) */
static void name_text(char *s, const char *name, uint32_t max)
{
    uint32_t n = len(name);
    for (uint32_t i = 0; i < n && i < max; i++) *s++ = name[i];
    *s = 0;
    while (n > max && s[-1] == '.') s--;
    if (n > max) put(s, "..");
}

static void draw_row(uint32_t i, int touched)
{
    const struct fu_file *f = &ic__fu_files[ic__fu_page * ROWS + i];
    int y = 24 + 62 * (int)i, off = f->kind != F_OK;
    uint32_t ink = off ? IC_COL_TEXT_OFF : touched ? IC_COL_TEXT_ON_LIGHT : IC_COL_TEXT;
    char s[24];
    ic_ui_list_row(i, 0, 0, touched ? 2 : 0);
    name_text(s, f->name, 20);
    text(12, y + 8, s, 18, ink, IC_TEXT_LEFT);
    if (!off)
        size_text(s, f->size);
    text(404, y + 38, f->kind == F_OTHER ? T_OTHER : f->kind == F_REGION ? T_REGION : off ? T_BADFILE : s, 14,
         off || touched ? ink : IC_COL_TEXT_SUB, IC_TEXT_RIGHT);
}

static void draw_list(void)
{
    uint32_t at = ic__fu_page * ROWS;
    begin();
    title(T_LIST, 1);
    if (!ic__fu_count) {
        char s[40];
        put(put(put(s, T_NONE_A), IC_FU_FOLDER), T_NONE_B);
        text(12, 60, s, 17, IC_COL_TEXT, IC_TEXT_LEFT);
        text(12, 86, T_NONE_2, 17, IC_COL_TEXT, IC_TEXT_LEFT);
    }
    for (uint32_t i = 0; i < ROWS && at + i < ic__fu_count; i++)
        draw_row(i, 0);
    ic_ui_scrollbar(at, ROWS, ic__fu_count ? ic__fu_count : ROWS);
    ic_ui_side_buttons(pages() > 1u, pages() > 1u, 1);
    end();
    ic__fu_screen = S_LIST;
    row = 0;
}

/* a window with up to three lines; a bar under them while something runs */
static void draw_window(const char *a, const char *b, const char *c, int running)
{
    char s[24];
    uint32_t s0 = ic__fu_screen;
    int writing = s0 == S_ASK || s0 == S_PREPARING || s0 == S_SAVE || s0 == S_SAVING;
    begin();
    title(writing ? T_WRITE : T_LIST, !writing);
    ic_gfx_fill(40, 70, 330, 130, IC_COL_DIALOG_FRAME);
    ic_gfx_fill(42, 72, 326, 126, IC_COL_BG);
    if (a) {
        name_text(s, a, 20);
        text(56, 84, s, 17, IC_COL_TEXT, IC_TEXT_LEFT);
    }
    text(56, 112, b, 17, IC_COL_TEXT, IC_TEXT_LEFT);
    text(56, 136, c, 17, IC_COL_TEXT, IC_TEXT_LEFT);
    if (running)
        ic_gfx_frame(56, 170, BAR_W + 2u, 9, 0, IC_COL_TEXT);
    bar = 0;
    ic_ui_side_buttons(0, 0, 1);
    end();
}

static void draw_bar(void)
{
    uint32_t w = ic__fu_prog * BAR_W / 1000u;
    if (w <= bar || w > BAR_W)
        return;
    ic__overlay_locked = 0;
    ic_gfx_fill(57u + bar, 171, w - bar, 7, IC_COL_SELECT);
    ic__overlay_locked = 1;
    bar = w;
}

static void button(uint32_t x, uint32_t y, const char *t, int down)
{
    ic_ui_button(x, y, BTN_W, BTN_H, IC_BTN_DARK, down ? IC_STATE_PRESSED : IC_STATE_NORMAL, "", 0);
    text((int)(x + BTN_W / 2u), (int)y + 13, t, 17, IC_COL_TEXT, IC_TEXT_CENTRE);
}

static void draw_yes(int down)
{
    ic__overlay_locked = 0;
    button(YES_X, BTN_Y, T_YES, down);
    ic__overlay_locked = 1;
}

/* the yellow page, with [NO] and [YES] */
static void yellow(void)
{
    begin();
    title(T_WRITE, 0);
    ic_gfx_fill(0, 24, 420, 247, COL_NOTICE);
    ic_ui_side_buttons(0, 0, 1);
    button(NO_X, BTN_Y, T_NO, 0);
    button(YES_X, BTN_Y, T_YES, 0);
}

static void draw_notice(void)
{
    static const struct { const char *a, *b; uint8_t a_len, red; } lines[] = {      /* a string is at most 240 dots wide */
        {T_N1A, T_N1B, 8, 0}, {T_N2A, T_N2B, 11, 0}, {T_N3A, T_N3B, 8, 0}, {T_N4A, T_N4B, 11, 1}, {T_N5A, T_N5B, 6, 1},
        {T_N6A, T_N6B, 9, 1}, {T_N7A, T_N7B, 7, 1}, {T_AGREE, "", 0, 0}};
    yellow();
    for (uint32_t i = 0; i < sizeof lines / sizeof lines[0]; i++) {
        int y = 29 + 23 * (int)i;
        uint32_t ink = lines[i].red ? COL_RED : IC_COL_TEXT_ON_LIGHT;
        text(10, y, lines[i].a, 17, ink, IC_TEXT_LEFT);
        text(10 + 17 * lines[i].a_len, y, lines[i].b, 17, ink, IC_TEXT_LEFT);
    }
    end();
    ic__fu_screen = S_NOTICE;
}

/* over what is on the screen, darkened, as the radio's own question */
static void draw_save(void)
{
    ic__launcher_screen();
    ic__text_drop();
    ic_ui_dialog("", 0, 0, -1);
    text(131, 78, T_SAVE_1, 17, IC_COL_TEXT, IC_TEXT_LEFT);
    text(131, 106, T_SAVE_2, 17, IC_COL_TEXT, IC_TEXT_LEFT);
    button(NO_X, DLG_BTN_Y, T_NO, 0);
    button(YES_X, DLG_BTN_Y, T_YES, 0);
    end();
    not_saved = 0;
    ic__fu_screen = S_SAVE;
}

/* the DAT's stock version is one that does not take a mod of this project any more (profile [dat_update] last_open) */
static int is_last(void)
{
#ifdef IC_DU_LAST_OPEN
    return ic__fu_info.ver[0] && ic__fu_refuses_mods();
#else
    return 0;
#endif
}

#define L_UNTIL_W 160                            /* where the second half of a line begins: the radios' font, measured */
#define SW_2B_X   243
#ifdef IC_FU_FEW_KANJI                           /* one letter more */
#define SW_3B_X   182
#else
#define SW_3B_X   165
#endif

static void draw_ask(void)
{
    static const char *const names[4] = {T_FILE, T_CONTENT, T_DEST, T_RUNNING};
    char v[4][40];
    int y = 138, hold = 197, top = 30, step = 26;
#ifdef IC_LOADER_SETUP
    int choice = ic__fu_loader_ok != 0u;         /* a DAT that takes no mod has none: its loader is never written */
    if (choice) { top = 27; step = 22; }
#endif
    name_text(v[0], ic__fu_files[file].name, 20);
    if (ic__fu_info.cfw[0])
        put(v[1], ic__fu_info.cfw);
    else
        put(put(v[1], "Icom Ver "), ic__fu_info.ver[0] ? ic__fu_info.ver : "---");
    put(put(v[2], ic__fu_to_b ? "B" : "A"), T_DEST_V);
    put(put(v[3], ic__fu_to_b ? "A" : "B"), T_RUNNING_V);
    yellow();
    for (int i = 0; i < 4; i++) {
        text(12, top + step * i, names[i], 17, IC_COL_TEXT_ON_LIGHT, IC_TEXT_LEFT);
        text(110, top + step * i, v[i], 17, IC_COL_TEXT_ON_LIGHT, IC_TEXT_LEFT);
    }
#ifdef IC_LOADER_SETUP
    if (choice) {
        text(12, CHOICE_Y + 5, T_LOADER, 17, IC_COL_TEXT_ON_LIGHT, IC_TEXT_LEFT);
        for (uint32_t i = 0; i < 2u; i++) {
            uint32_t x = i ? NEW_X : KEEP_X;
            ic_ui_button(x, CHOICE_Y, CHOICE_W, CHOICE_H, IC_BTN_DARK,
                         ic__fu_loader_new == i ? IC_STATE_ON_TEAL : IC_STATE_NORMAL, "", 0);
            text((int)(x + CHOICE_W / 2u), CHOICE_Y + 5, i ? T_L_WRITE : T_L_KEEP, 17, IC_COL_TEXT, IC_TEXT_CENTRE);
        }
        if (ic__fu_loader_new) {
            text(12, 150, T_L_UNTIL, 14, IC_COL_TEXT_ON_LIGHT, IC_TEXT_LEFT);
            text(L_UNTIL_W, 150, T_L_NONE, 14, IC_COL_TEXT_ON_LIGHT, IC_TEXT_LEFT);
        }
        y = 167;
        hold = 200;
    }
#endif
    if (is_last()) {
        text(12, y, T_LAST_A, 14, COL_RED, IC_TEXT_LEFT);
        text(156, y, T_LAST_B, 14, COL_RED, IC_TEXT_LEFT);
        y += 19;
    }
    text(12, y, T_KEEP_ON, 14, COL_RED, IC_TEXT_LEFT);
    text(12, y + (hold - y) / 2, T_RESTARTS, 14, IC_COL_TEXT_ON_LIGHT, IC_TEXT_LEFT);
    text(12, hold, T_HOLD, 14, IC_COL_TEXT_ON_LIGHT, IC_TEXT_LEFT);
    end();
    yes = 0;
    ic__fu_screen = S_ASK;
}

static void says(const char *a, const char *b, const char *c)
{
    draw_window(a, b, c, 0);
    ic__fu_screen = S_SAYS;
}

/* the last screen before a task is held is whole when this returns: see ic__fu_still */
static void settle(void)
{
    for (uint32_t i = 0, more = 0; i < 150u && more < 10u; i++) {
        more = ic_text_pending() ? 0u : more + 1u;   /* then ten more: both colour tables, a frame each */
        ic__text_tick();
        ic__ov_tick();
        ic_sleep_ms(20);
    }
}

static void still(const char *what, const char *then)
{
    begin();
    ic_ui_panel();
    ic_gfx_fill(30, 60, 420, 150, IC_COL_DIALOG_FRAME);
    ic_gfx_fill(32, 62, 416, 146, IC_COL_BG);
    text(240, 80, what, 18, IC_COL_TEXT, IC_TEXT_CENTRE);
    text(240, 120, T_KEEP_ON, 18, IC_COL_WARN, IC_TEXT_CENTRE);
    if (then)
        text(240, 166, then, 14, IC_COL_TEXT, IC_TEXT_CENTRE);
    end();
    settle();
}

/* Write mode is about to hold the UI task (this one) and the display task: the last screen, whole when this returns.
 * The display task draws the text, and a colour not used before reaches the layer's table in steps from ui.tick, which
 * does not come again: both are waited for here (at most 3 s; the write does not depend on them). */
void ic__fu_still(void)
{
    still(T_NOW, T_RESTARTS);
}

#ifdef IC_LOADER_SETUP
/* ---- the loader (loader_write.c calls these, in ui.tick) ---- */
int ic__fu_colour(void) { return ic_gfx_colors() > 2; }

void ic__fu_still_loader(void) { still(T_L_NOW, 0); }

/* how it ended; written: how to go to the other side. It stays until it is closed, or LOADER_MS */
void ic__fu_show_loader(int result)
{
    last_ms = now_ms();                          /* the try took its time in this very tick: the radio was not off */
    pressed = let_go = finger = key = row = yes = 0;
    if (!ic__fu_colour()) {
        ic__launcher_banner("CANNOT SHOW", "LOADER SETUP", "NOT ENOUGH MEMORY", 0);
        ic__fu_screen = S_SAYS;
        return;
    }
    if (result == LW_MODULE) { says(0, T_MODULE, T_OFF_ON); return; }
    if (result == LW_TX) { says(0, T_SENDING, T_CANNOT); return; }
    begin();
    title(T_LOADER, 0);
    if (result == LW_WRITTEN || result == LW_ALREADY) {
        ic_gfx_fill(20, 48, 385, 168, IC_COL_DIALOG_FRAME);
        ic_gfx_fill(22, 50, 381, 164, IC_COL_BG);
        text(36, 62, T_L_DONE, 17, IC_COL_TEXT, IC_TEXT_LEFT);
        text(36, 94, T_SWITCH, 17, IC_COL_SELECT, IC_TEXT_LEFT);
        text(36, 122, T_SW_1, 17, IC_COL_TEXT, IC_TEXT_LEFT);
        text(36, 150, T_SW_2A, 17, IC_COL_TEXT, IC_TEXT_LEFT);
        text(SW_2B_X, 150, T_SW_2B, 17, IC_COL_TEXT, IC_TEXT_LEFT);
        text(36, 178, T_SW_3A, 17, IC_COL_TEXT, IC_TEXT_LEFT);
        text(SW_3B_X, 178, T_SW_3B, 17, IC_COL_TEXT, IC_TEXT_LEFT);
    } else {
        ic_gfx_fill(40, 70, 330, 130, IC_COL_DIALOG_FRAME);
        ic_gfx_fill(42, 72, 326, 126, IC_COL_BG);
        text(56, 84, T_L_FAIL, 17, IC_COL_WARN, IC_TEXT_LEFT);
        text(56, 112, T_L_NONE, 17, IC_COL_TEXT, IC_TEXT_LEFT);
    }
    ic_ui_side_buttons(0, 0, 1);
    end();
    loader_ms = now_ms();
    ic__fu_screen = S_LOADER;
}
#endif

/* ---------------------------------------------------------------- what the user does ---------- */
/* launcher.c, touch.event and key.filter, while ic__fu_screen is not 0 */
void ic__fu_touch(int down, int press, uint32_t x, uint32_t y)
{
    if (down) {
        finger_x = x;
        finger_y = y;
        finger_ms = now_ms();
        if (press) pressed = 1;
    } else if (finger) {
        let_go = 1;
    }
    finger = (uint32_t)down;
}

void ic__fu_key(uint32_t k) { key = k; }

/* the launcher: the row was chosen */
void ic__fu_choose(void) { ic__fu_asked = 1; }

static void close_all(void)
{
    ic__fu_cancel = 1;
    ic__fu_screen = S_OFF;
    ic__launcher_screen_off();
}

static int in(uint32_t x, uint32_t y, uint32_t x0, uint32_t y0, uint32_t w, uint32_t h)
{
    return x >= x0 && x < x0 + w && y >= y0 && y < y0 + h;
}

static void turn(int by)
{
    uint32_t n = pages();
    if (n < 2u)
        return;
    ic__fu_page = by > 0 ? (ic__fu_page + 1u) % n : (ic__fu_page + n - 1u) % n;
    draw_list();
}

static void back(void)
{
    uint32_t s = ic__fu_screen;
    if (s == S_SAVING)
        return;                                  /* it ends by itself */
    if (s == S_CHECKING || s == S_PREPARING)
        ic__fu_cancel = 1;                       /* the worker ends soon, then the list comes back */
    else if (s == S_SAVE)
        draw_notice();
    else if (s == S_SAYS && not_saved)
        draw_save();
    else if (s == S_ASK || (s == S_SAYS && ic__fu_count))
        draw_list();
    else
        close_all();
}

static void check(uint32_t i)
{
    file = i;
    draw_window(ic__fu_files[i].name, T_CHECKING, T_WAIT, 1);
    ic__fu_screen = S_CHECKING;
    if (!ic__fu_start(J_CHECK, i))
        says(0, T_NOT_RUN, "");
}

/* The settings, by the firmware's own save: its SD task is asked as its own screens do, from this task (the UI's). The
 * file's name comes from the worker first (J_NAME). */
static void save_it(void)
{
    not_saved = 1;                               /* until it is done */
    ic__fu_screen = S_SAVING;
    if (ic__fu_start(J_NAME, 0))
        draw_window(0, T_SAVING_SET, T_WAIT, 0);
    else
        says(0, T_NOT_SAVED, "");
}

static void save_tick(uint32_t t)
{
    typedef int (*poll_fn)(int *error);
    int e = 0, r = ic__fu_save_step > 1u ? ((poll_fn)IC_FU_SAVE_POLL)(&e) : 1;
    if (ic__fu_save_step == 1u) {
        if (((int (*)(void))IC_FU_SAVE_TAKE)()) {
            ((void (*)(uint32_t))IC_FU_SAVE_SPACE)(0);
            ic__fu_save_step = 2;
            return;
        }
        if (t - save_ms < TAKE_MS)               /* the radio itself is at the card */
            return;
    } else if (r > 0) {
        return;
    } else if (!r && ic__fu_save_step == 2u && ic__fu_sending()) {
        r = 1;                                   /* the gathering holds the UI task (IC-705: 2 s) */
        ((void (*)(void))IC_FU_SAVE_GIVE)();
    } else if (!r && ic__fu_save_step == 2u) {
        /* the firmware's save writes what its screen gathered into a buffer before: the same here */
        uint32_t at = 0;
        do
            at = ((uint32_t (*)(uint32_t))IC_FU_SAVE_GATHER)(at);
        while (IC_FU_SAVE_BYTES && at < IC_FU_SAVE_BYTES);
        uint32_t head[16] = {0};                 /* it copies 60 bytes: the file's name, the rest it fills in */
        const char *name = ic__fu_save_path + sizeof "C:\\" IC_FU_FOLDER "\\Setting\\" - 1u;
        put((char *)head, name);
        ((void (*)(const char *, const void *, uint32_t))IC_FU_SAVE_START)(ic__fu_save_path, head, 1);
        ic__fu_save_step = 3;
        return;
    } else {
        ((void (*)(void))IC_FU_SAVE_GIVE)();
    }
    ic__fu_save_step = 0;
    if (ic__fu_screen != S_SAVING)
        return;                                  /* closed meanwhile */
    if (r) {
        says(0, T_NOT_SAVED, "");
    } else {
        not_saved = 0;
        draw_list();
    }
}

static void write_it(void)
{
    if (ic__fu_sending()) {
        ic__fu_result = R_TX;
        says(0, T_SENDING, T_CANNOT);
        return;
    }
    draw_window(ic__fu_files[file].name, T_CHECKING, T_WAIT, 1);
    stage = 0;
    ic__fu_screen = S_PREPARING;
    if (!ic__fu_start(J_WRITE, file))
        says(0, T_NOT_RUN, "");
}

/* the row under the finger + 1; 0: none that can be chosen */
static uint32_t row_at(uint32_t x, uint32_t y)
{
    if (x >= 413u || y < 24u || y >= 24u + 62u * ROWS)
        return 0;
    uint32_t i = (y - 24u) / 62u;
    uint32_t at = ic__fu_page * ROWS + i;
    return at < ic__fu_count && ic__fu_files[at].kind == F_OK ? i + 1u : 0u;
}

static void touches(uint32_t t)
{
    uint32_t x = finger_x, y = finger_y, s = ic__fu_screen;
    if (pressed) {
        pressed = 0;
        if (in(x, y, 420, 226, 60, 46)) {
            back();
            return;
        }
        if (s == S_LIST && in(x, y, 420, 119, 60, 86)) { turn(1); return; }
        if (s == S_LIST && in(x, y, 420, 26, 60, 86)) { turn(-1); return; }
        if (s == S_LIST && (row = row_at(x, y)) != 0u) {
            ic__overlay_locked = 0;
            draw_row(row - 1u, 1);
            ic__overlay_locked = 1;
        }
        if ((s == S_ASK || s == S_NOTICE) && in(x, y, NO_X, BTN_Y, BTN_W, BTN_H)) { back(); return; }
        if (s == S_NOTICE && in(x, y, YES_X, BTN_Y, BTN_W, BTN_H)) { draw_save(); return; }
        if (s == S_SAVE && in(x, y, NO_X, DLG_BTN_Y, BTN_W, BTN_H)) { draw_list(); return; }
        if (s == S_SAVE && in(x, y, YES_X, DLG_BTN_Y, BTN_W, BTN_H)) { save_it(); return; }
#ifdef IC_LOADER_SETUP
        if (s == S_ASK && ic__fu_loader_ok)
            for (uint32_t i = 0; i < 2u; i++)
                if (in(x, y, i ? NEW_X : KEEP_X, CHOICE_Y - 4u, CHOICE_W, CHOICE_H + 8u) && ic__fu_loader_new != i) {
                    ic__fu_loader_new = i;
                    draw_ask();
                    return;
                }
#endif
        if (s == S_ASK && in(x, y, YES_X, BTN_Y, BTN_W, BTN_H)) {
            yes = 1;
            yes_ms = t;
            draw_yes(1);
        }
    }
    if (yes && (s != S_ASK || let_go || !finger || t - finger_ms >= 500u || !in(x, y, YES_X, BTN_Y, BTN_W, BTN_H))) {
        yes = 0;                                 /* let go, slid off, or no touch reading for half a second */
        if (s == S_ASK)
            draw_yes(0);
    }
    if (yes && t - yes_ms >= HOLD_YES_MS) {
        yes = 0;
        write_it();
        return;
    }
    if (let_go) {
        let_go = 0;
        uint32_t r = row;
        row = 0;
        if (s == S_LIST && r) {
            if (row_at(x, y) == r) {
                check(ic__fu_page * ROWS + r - 1u);
                return;
            }
            ic__overlay_locked = 0;
            draw_row(r - 1u, 0);                 /* slid off it */
            ic__overlay_locked = 1;
        }
    }
}

static void job_done(uint32_t r)
{
    uint32_t s = ic__fu_screen;
    if (s == S_SAVING) {
        if (r == R_LOOKED) {
            save_ms = now_ms();
            ic__fu_save_step = 1;
        } else {
            says(0, T_NOT_SAVED, "");
        }
    } else if (s == S_READING && r == R_LOOKED && ic__fu_count)
        draw_notice();
    else if (r == R_CANCEL || (s == S_READING && r == R_LOOKED))
        draw_list();
    else if (s == S_CHECKING && r == R_LOOKED) {
        ic__fu_loader_new = 0;                   /* the loader stays, unless it is chosen for this DAT */
        draw_ask();
    }
    else if (r == R_CARD)
        says(0, T_CARD, "");
    else if (r == R_TX)
        says(0, T_SENDING, T_CANNOT);
#ifdef IC_LOADER_SETUP
    else if (r == R_SIDE)
        says(ic__fu_files[file].name, T_L_NO_WAY, T_CANNOT);
#endif
    else if (r == R_FORM)
        says(ic__fu_files[file].name, T_FORM, T_CANNOT);
    else if (r == R_FONTS)
        says(ic__fu_files[file].name, T_FONTS, T_CANNOT);
    else
        says(ic__fu_files[file].name, T_BAD, T_CANNOT);
}

static void open_screens(void)
{
    ic__fu_page = ic__fu_count = 0;
    pressed = let_go = finger = key = row = yes = not_saved = 0;
    if (ic_gfx_colors() <= 2) {                  /* no memory for the colour layer: there is only the small font */
        ic__launcher_banner("CANNOT SHOW", "FW UPDATE", "NOT ENOUGH MEMORY", 0);
        ic__fu_screen = S_SAYS;
        return;
    }
    if (ic__sd_loaded >= 0 || ic__loader_busy) {
        ic__fu_result = R_MODULE;
        says(0, T_MODULE, T_OFF_ON);
    } else if (ic__fu_sending()) {
        ic__fu_result = R_TX;
        says(0, T_SENDING, T_CANNOT);
    } else if (!ic__fu_ready() || !ic__fu_start(J_LIST, 0)) {
        ic__fu_result = R_FAILED;
        says(0, T_NOT_RUN, "");
    } else {
        draw_window(0, T_WAIT, "", 0);
        ic__fu_screen = S_READING;
    }
}

/* every ui.tick (called from ic__loader_tick) */
void ic__fu_tick(void)
{
    static uint32_t running;                     /* a job is out: its end is waited for, whatever the screen is */
    uint32_t t = now_ms(), gone = t - last_ms >= 3000u;
    last_ms = t;
#ifdef IC_RADIO_POWER
    gone |= *(volatile uint8_t *)IC_RADIO_POWER == IC_RADIO_POWER_OFF;
#endif
    if (ic__fu_screen && gone)                   /* the radio was switched off: a question from before is no question now */
        close_all();
    /* the last screen's text first: the display task may be in the middle of a string, which would land on the next one */
    if (ic__fu_screen && ic_text_pending() && t - text_ms < 1000u)
        return;
    if (ic__fu_mode == 1u)
        ic__fu_hold_ui();                        /* comes back only when it refused */
    if (running && ic__fu_done) {
        running = 0;
        if (ic__fu_screen)
            job_done(ic__fu_done);
    }
    if (ic__fu_save_step)
        save_tick(t);
    if (ic__fu_asked && !running && !ic__fu_save_step) {
        ic__fu_asked = 0;
        if (!ic__fu_screen && ic__overlay_ready())
            open_screens();
    }
    if (!ic__fu_screen)
        return;
#ifdef IC_LOADER_SETUP
    if (ic__fu_screen == S_LOADER && t - loader_ms >= LOADER_MS) {
        close_all();
        return;
    }
#endif
    uint32_t k = key, s = ic__fu_screen;
    key = 0;
#ifdef IC_DIAL_MAIN_AT
    uint32_t dial = ic__dial_count(IC_DIAL_MULTI);
    int d = (int8_t)(uint8_t)(dial - dial_last);
    dial_last = dial;
    if (s == S_LIST && d && !row)
        turn(d);
#endif
    if (k == IC_KEY_EXIT)
        back();
    else if (k == IC_KEY_MENU || k == IC_KEY_QUICK || k == IC_KEY_FUNCTION || k == IC_KEY_AUTOTUNE)
        close_all();
    else if (s == S_LIST && (k == IC_KEY_MIC_DOWN || k == IC_KEY_MULTI))
        turn(1);
    else if (s == S_LIST && k == IC_KEY_MIC_UP)
        turn(-1);
    else
        touches(t);
    s = ic__fu_screen;
    running = (s == S_READING || s == S_CHECKING || s == S_PREPARING || (s == S_SAVING && !ic__fu_save_step)) || (running && !ic__fu_done);
    if (s == S_PREPARING && ic__fu_saving && !stage) {
        stage = 1;
        draw_window(ic__fu_files[file].name, T_SAVING, T_WAIT, 1);
    }
    if (s == S_CHECKING || s == S_PREPARING)
        draw_bar();
}

#endif /* IC_FW_UPDATE */
