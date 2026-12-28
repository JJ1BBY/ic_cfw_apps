/* SDK: the common entry point for modules, MIT.
 * Holding QUICK (about 0.8 s) opens a list of the modules that have a
 * [launcher] in their module.toml; a short press still goes to the radio
 * (its QUICK menu). An entry that does not fit the radio's mode now is
 * drawn dotted ("grey") and cannot be chosen; the launcher never changes the
 * mode. Tapping an entry closes the list and calls the module's entry
 * function (from ui.tick, task context); EXIT or [CLOSE] closes it, and so
 * do QUICK again, MENU, FUNCTION and AUTOTUNE. The
 * same list also opens from a button of ours on the radio's FUNCTION
 * screen, page 2 (an empty slot of the radio's).
 * While the list is shown, keys and touches go to it (input grab) and the
 * modules' own overlay drawing is held back (ic__overlay_locked).
 * More than 7 entries: pages of 7, the page number in the title bar; the
 * microphone's UP / DOWN keys, MULTI (next), the MULTI dial and the [<] [>] buttons turn
 * them, around from the last to the first.
 * Drawn in the radio's style when the layer has colour (:
 * title bar, rows of 62 pixels, 4 to a page, scroll mark, side buttons
 * up / down / back); with the 2-colour layer, 7 rows of 30 pixels and
 * [<] [>] [CLOSE] at the bottom. */
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"
#include "ic_settings.h"

void ic__sdk_grab(int on);                 /* runtime.c: the SDK's own hold, apart from the module's */

#ifdef IC_LOADER
/* the SD loader's resident part: the list is the card's modules, made at
 * power-on by the loader (loader.c); choosing one asks the
 * loader to load it (or, if it is the one in RAM, to call its entry) */
extern struct ic__launch ic__sd_launch[];
extern volatile uint32_t ic__sd_count;
extern volatile int32_t ic__sd_loaded;      /* the entry in RAM now, -1 none */
extern volatile uint32_t ic__loader_busy;   /* carrying out a choice (its banner is shown) */
void ic__loader_choose(uint32_t i);
#define ic__launch_table ic__sd_launch
#if defined(IC_LOADER_SETUP) && defined(IC_FW_UPDATE)
#define ic__launch_count (ic__sd_count + 2u)      /* the rows LOADER SETUP and FW UPDATE */
#elif defined(IC_LOADER_SETUP) || defined(IC_FW_UPDATE)
#define ic__launch_count (ic__sd_count + 1u)      /* one extra row (LOADER SETUP or FW UPDATE) */
#else
#define ic__launch_count ic__sd_count
#endif
#else
extern const struct ic__launch ic__launch_table[] __attribute__((weak));
extern const uint32_t ic__launch_count __attribute__((weak));
#endif
extern volatile uint32_t ic__ticks;
extern volatile uint32_t ic__overlay_locked;
uint32_t ic__overlay_print_dim(uint32_t x, uint32_t y, const char *s, int scale);
int ic__overlay_ready(void);

#define HOLD_TICKS 1200u          /* keyscans: about 0.8 s (the emulator: ~1.5 per ms, notes) [G] */
#define ROW_Y 24u
#define BTN_Y 236u
/* rows: the radio's list (colour) or the plain one */
#define COLOUR (ic_gfx_colors() > 2)
#define ROW_H (COLOUR ? 62u : 30u)
#define MAX_ROWS (COLOUR ? 4u : 7u)

static volatile uint32_t open_now, epoch, pending;   /* pending: entry index + 1 */
volatile uint32_t ic__launch_page;                   /* shown: entries page * MAX_ROWS.. (a test reads it) */
static uint32_t quick_at, quick_down, opened_by_hold, prev_key, touching, hold_grab, quick_closed;
/* QUICK kept from the radio while it may become a hold (ic__launcher_key):
 * 1 = pressed, not decided; 2 = it was short: give the radio its QUICK at the
 * next scan; 3 = given: let the input go at the scan after */
static volatile uint32_t quick_kept;
static uint32_t quick_kept_at;
#define QUICK_SEEN_TICKS 160u     /* 0.1 s: the key matrix must show the press by then */

#ifdef IC_FW_UPDATE
/* the firmware updater's screens (core/src/fw_screen.c): while one is up the input is theirs */
extern volatile uint32_t ic__fu_screen;
void ic__fu_touch(int down, int press, uint32_t x, uint32_t y);
void ic__fu_key(uint32_t k);
#ifdef IC_FU_IN_AREA
#define WITH_UPDATER __attribute__((section(".fu_text")))   /* called only while it is there: beside it (split.py) */
#else
#define WITH_UPDATER
#endif
#endif

/* ---- "the band is hidden" (ic_ui_band_notice, ic705.h): the IC-9700 with its two bands shown ---- */
#define NOTICE_Y 152u
#define NOTICE_H 120u
#define NOTICE_MS 3000u
static volatile uint32_t notice;           /* 0 none, 1 asked for, 2 shown, 3 taken off by a finger still down */
void ic__text_drop(void);

#if defined(IC_UI_TWO_BANDS_AT) && defined(IC_MS_COUNTER)
static char notice_name[13];
static uint32_t notice_at;

void ic_ui_band_notice(const char *name)
{
    if (!name || notice || !ic_ui_two_bands())
        return;
    uint32_t i = 0;
    for (; i < sizeof notice_name - 1u && name[i]; i++)
        notice_name[i] = name[i];
    notice_name[i] = 0;
    notice = 1;
}

static void notice_line(uint32_t y, const char *a, const char *b, uint32_t ink)
{
    if (COLOUR) {
        uint32_t x = (480u - ic_gfx_text_width(a, 2) - ic_gfx_text_width(b, 2)) / 2u;
        ic_gfx_text(ic_gfx_text(x, y, a, 2, ink), y, b, 2, ink);
    } else {
        ic_overlay_print(ic_overlay_print(100, y, a, 2, 1), y, b, 2, 1);
    }
}

static void notice_hide(void)
{
    if (notice != 2u)
        return;
    ic__overlay_locked = 0;
    ic_overlay_show(0);
}

static void notice_end(void)
{
    notice_hide();
    if (notice)
        epoch++;                           /* the module draws its own again */
    notice = 0;
}

static void notice_tick(void)
{
    if (notice == 2u && (!ic_ui_two_bands() || *(const volatile uint32_t *)IC_MS_COUNTER - notice_at >= NOTICE_MS))
        notice_end();
    if (notice != 1u || open_now)
        return;
#ifdef IC_LOADER
    if (ic__loader_busy)                   /* its banner is over the whole screen */
        return;
#endif
#ifdef IC_UI_MODE_LIST
    if (ic_ui_mode_list_open())            /* started from the mode list's button: after the list */
        return;
#endif
    if (!ic_ui_two_bands() || (!ic__overlay_ready() && !ic_overlay_open(0, 272))) {
        notice_end();
        return;
    }
    ic__text_drop();
    ic__overlay_locked = 0;
    if (COLOUR) {
        ic_gfx_fill(0, NOTICE_Y, 480, NOTICE_H, IC_COL_BG);
        ic_gfx_frame(0, NOTICE_Y, 480, NOTICE_H, 0, IC_COL_DIALOG_FRAME);
    } else {
        ic_overlay_background(0xFF000000u);
        ic_overlay_clear();
    }
    notice_line(NOTICE_Y + 32u, notice_name, " BAND IS HIDDEN", IC_COL_TEXT);
    notice_line(NOTICE_Y + 68u, "DUALWATCH OFF ", "SHOWS IT", IC_COL_TEXT_SUB);
    ic_overlay_window(NOTICE_Y, NOTICE_H);
    ic_overlay_show(1);
    ic__overlay_locked = 1;
    notice_at = *(const volatile uint32_t *)IC_MS_COUNTER;
    notice = 2;
    ic_log("launcher.band_hidden");
}
#else
void ic_ui_band_notice(const char *name) { (void)name; }
static void notice_hide(void) { }
static void notice_end(void) { }
static void notice_tick(void) { }
#endif

static int allowed(uint32_t i)
{
#ifdef IC_RADIO_MODE
    uint8_t mode = *(const volatile uint8_t *)IC_RADIO_MODE;
#ifdef IC_RADIO_MODE_MAP
    static const uint8_t map[][2] = { IC_RADIO_MODE_MAP };   /* the radio's number -> the SDK's (profile [mode_map]) */
    for (uint32_t k = 0; k < sizeof map / sizeof map[0]; k++)
        if (map[k][0] == mode) {
            mode = map[k][1];
            break;
        }
#endif
    return mode < 32u && (ic__launch_table[i].modes >> mode & 1u);
#else
    return ic__launch_table[i].modes == 0xFFFFFFFFu;
#endif
}

static uint32_t pages(void)
{
    return (ic__launch_count + MAX_ROWS - 1u) / MAX_ROWS;
}

/* "n/m" (up to 2 digits each) */
static void page_text(char *t)
{
    uint32_t a = ic__launch_page + 1u, b = pages(), k = 0;
    if (a >= 10u)
        t[k++] = (char)('0' + a / 10u % 10u);
    t[k++] = (char)('0' + a % 10u);
    t[k++] = '/';
    if (b >= 10u)
        t[k++] = (char)('0' + b / 10u % 10u);
    t[k++] = (char)('0' + b % 10u);
    t[k] = 0;
}

void ic__text_drop(void);

static void draw_colour(void)
{
    uint32_t first = ic__launch_page * MAX_ROWS;
    char t[8];
    ic__text_drop();                       /* a module's text still queued would land on the list */
    ic__overlay_locked = 0;
    ic_ui_panel();
    page_text(t);
    ic_ui_title("MODULES", pages() > 1u ? t : 0);
    for (uint32_t r = 0; r < MAX_ROWS; r++) {
        uint32_t i = first + r, y = ROW_Y + r * ROW_H;
        if (i >= ic__launch_count) {
            ic_gfx_fill(0, y, 1, ROW_H, IC_COL_FRAME);
            continue;
        }
        const char *value = 0;
        int here = 0;
#ifdef IC_LOADER
        here = (int32_t)i == ic__sd_loaded;
        value = here ? "IN RAM" : 0;                   /* the module in RAM now: its row as the cursor */
#endif
        ic_ui_list_row(r, 0, value, here);
        uint32_t ink = !allowed(i) ? IC_COL_TEXT_OFF : here ? IC_COL_TEXT_ON_LIGHT : IC_COL_TEXT;
        if (!ic_text(12, (int)(value ? y + 6u : y + 19u), ic__launch_table[i].name, 18, ink, IC_TEXT_LEFT))
            ic_gfx_text(12, value ? y + 10u : y + 24u, ic__launch_table[i].name, 2, ink);
    }
    ic_ui_scrollbar(first, MAX_ROWS, ic__launch_count);
    ic_ui_side_buttons(pages() > 1u, pages() > 1u, 1);
    ic_overlay_window(0, 272);
    ic_overlay_show(1);
    ic__overlay_locked = 1;
}

static void draw(void)
{
    if (COLOUR) {
        draw_colour();
        return;
    }
    uint32_t first = ic__launch_page * MAX_ROWS;
    uint32_t n = ic__launch_count > first ? ic__launch_count - first : 0u;
    if (n > MAX_ROWS)
        n = MAX_ROWS;
    ic__overlay_locked = 0;
    ic_overlay_background(0xFF000000u);
    ic_overlay_clear();
    ic_overlay_paint(0, 0, 480, 18, 1);
    ic_overlay_print(4, 1, "MODULES", 2, 0);
    if (pages() > 1u) {
        char t[8];
        page_text(t);
        ic_overlay_print(400, 1, t, 2, 0);
        ic_overlay_paint(4, BTN_Y, 60, 32, 1);
        ic_overlay_print(28, BTN_Y + 9u, "<", 2, 0);
        ic_overlay_paint(72, BTN_Y, 60, 32, 1);
        ic_overlay_print(96, BTN_Y + 9u, ">", 2, 0);
    }
    for (uint32_t r = 0; r < n; r++) {
        uint32_t i = first + r;
        uint32_t y = ROW_Y + r * ROW_H;
        if (allowed(i)) {
            ic_overlay_paint(4, y, 472, ROW_H - 4u, 1);
            ic_overlay_print(12, y + 6u, ic__launch_table[i].name, 2, 0);
        } else {
            ic__overlay_print_dim(12, y + 6u, ic__launch_table[i].name, 2);   /* "grey": not now */
        }
#ifdef IC_LOADER
        if ((int32_t)i == ic__sd_loaded)             /* the module in RAM now */
            ic_overlay_print(452, y + 6u, "*", 2, allowed(i) ? 0 : 1);
#endif
    }
    ic_overlay_paint(352, BTN_Y, 124, 32, 1);
    ic_overlay_print(370, BTN_Y + 9u, "CLOSE", 2, 0);
    ic_overlay_window(0, 272);
    ic_overlay_show(1);
    ic__overlay_locked = 1;
}

static void open_list(void)
{
#ifdef IC_LOADER
    if (ic__loader_busy) {                 /* the banner says what is being done; wait for it */
        ic_log("launcher.busy");
        return;
    }
#endif
    if (!ic__overlay_ready() && !ic_overlay_open(0, 272))
        return;
    notice_end();
    ic__launch_page = 0;
#ifdef IC_LOADER
    if (ic__sd_loaded >= 0)                /* the page with the module in RAM */
        ic__launch_page = (uint32_t)ic__sd_loaded / MAX_ROWS;
#endif
    open_now = 1;
    ic__sdk_grab(1);
    draw();
    ic_log("launcher.open");
}

/* keep: the grab stays a little longer, so the touch or key that closed the
 * list is not also taken by the radio (a tap on its own screen, or EXIT,
 * which would also close the screen under the list). The touch handler lets
 * it go when no finger is on the screen (the next measurement after a key). */
static void close_list(int keep)
{
    open_now = 0;
    ic__text_drop();                       /* the list's own text still queued would land on what comes next */
    ic__overlay_locked = 0;
    ic_overlay_show(0);
    if (keep)
        hold_grab = 1;
    else
        ic__sdk_grab(0);
    epoch++;                               /* modules redraw their own overlay */
}

/* the next (+1) or the previous (-1) page, around */
static void turn(int by)
{
    uint32_t n = pages();
    if (n < 2u)
        return;
    ic__launch_page = by > 0 ? (ic__launch_page + 1u) % n : (ic__launch_page + n - 1u) % n;
    draw();
    ic_log_u32("launcher.page", ic__launch_page);
}

#ifdef IC_FU_IN_AREA
WITH_UPDATER static __attribute__((noinline)) uint32_t updater_key(uint32_t k, uint32_t edge)
{
    if (edge)
        ic__fu_key(k);
    if (k == IC_KEY_QUICK)
        quick_closed = 1;                      /* this press, held on, does not open the list */
    return k == IC_KEY_LOCK ? k : 0;
}

WITH_UPDATER static __attribute__((noinline)) void updater_touch(int t, int press, uint32_t x, uint32_t y)
{
    ic__fu_touch(t, press, t ? x : 0u, t ? y : 0u);
}
#endif

/* key.filter, before the modules' handlers: while the list is shown, keys
 * are its own (EXIT closes it); otherwise everything goes on as before (a
 * short QUICK press opens the radio's QUICK menu) */
uint32_t ic__launcher_key(uint32_t k)
{
    uint32_t edge = k && k != prev_key;
    prev_key = k;
    if (notice == 2u && edge) {            /* any key takes the notice off; EXIT does no more than that */
        notice_end();
        if (k == IC_KEY_EXIT) {
            hold_grab = 1;
            ic__sdk_grab(1);
            return 0;
        }
    }
#ifdef IC_FU_IN_AREA
    if (ic__fu_screen)
        return updater_key(k, edge);
#elif defined(IC_FW_UPDATE)
    if (ic__fu_screen) {
        if (edge)
            ic__fu_key(k);
        if (k == IC_KEY_QUICK)
            quick_closed = 1;                  /* this press, held on, does not open the list */
        return k == IC_KEY_LOCK ? k : 0;
    }
#endif
#if defined(IC_LAUNCHER_ROWS) && defined(IC_LAUNCHER_KEY_PENDING)
    /* QUICK: the radio opens its QUICK menu at the press, so a hold left that
     * menu open under the list. The press is kept from the radio (the SDK's
     * hold on the input makes this function's answer count); a short press is
     * given to it when the key comes up (watch_quick), a hold opens the list
     * and the radio never sees the key.
     * Giving it: the firmware's key handler (0x2007D6C0) takes the key from
     * its own byte (profile [launcher] key_pending: 0x2038042C + 5, written by
     * the scan 0x2007F010 at the press and cleared by the handler); what this
     * function answers only says "there is a key". [V emulator 2026-12-04] */
    if (quick_kept == 3u) {
        quick_kept = 0;
        if (!open_now && !hold_grab)
            ic__sdk_grab(0);
    }
    if (quick_kept == 2u) {
        quick_kept = 3;
#ifdef IC_LAUNCHER_QUICK_CODE
        *(volatile uint8_t *)IC_LAUNCHER_KEY_PENDING = IC_LAUNCHER_QUICK_CODE;   /* the radio's own code (IC-7300) */
#else
        *(volatile uint8_t *)IC_LAUNCHER_KEY_PENDING = IC_KEY_QUICK;
#endif
        return IC_KEY_QUICK;                   /* once, as the radio's own scan gives it */
    }
    if (!open_now && !quick_kept && edge && k == IC_KEY_QUICK && ic__launch_count && !ic_input_grabbed()) {
        quick_kept = 1;
        quick_kept_at = ic__ticks;
        ic__sdk_grab(1);
        return 0;
    }
    if (quick_kept == 1u && !open_now)
        return k == IC_KEY_QUICK ? 0 : k;      /* other keys pass */
#endif
    if (open_now) {
        /* as the radio's own menus do, these keys close the list (the owner,
         * 2026-12-11): EXIT, QUICK again, MENU, FUNCTION, AUTOTUNE (not SPEECH/LOCK).
         * The grab stays for this scan: the radio never sees the key, so it
         * opens nothing of its own. */
        if (edge && (k == IC_KEY_EXIT || k == IC_KEY_QUICK || k == IC_KEY_MENU || k == IC_KEY_FUNCTION
                     || k == IC_KEY_AUTOTUNE)) {
            if (k == IC_KEY_QUICK)
                quick_closed = 1;          /* this press, held on, does not open the list again */
            close_list(1);
        }
        else if (edge && (k == IC_KEY_MIC_DOWN || k == IC_KEY_MULTI))
            turn(1);
        else if (edge && k == IC_KEY_MIC_UP)
            turn(-1);
        /* SPEECH/LOCK goes on to the radio, the list stays: it speaks the
         * frequency and mode as on its own screens (the owner, 2026-12-11) */
        return k == IC_KEY_LOCK ? k : 0;
    }
    return k;
}

/* QUICK held: key.filter gets its code once, at the press, so the hold is
 * read from the key matrix the sub-CPU sends (profile [launcher]) */
static void watch_quick(void)
{
#ifdef IC_LAUNCHER_ROWS
    uint32_t held = *(const volatile uint8_t *)(IC_LAUNCHER_ROWS + IC_LAUNCHER_QUICK_ROW) >> IC_LAUNCHER_QUICK_BIT & 1u;
    if (!held) {
        /* up again before the hold time: the radio gets its QUICK now. The key
         * code can come a little before the matrix shows the key: not "up"
         * until the matrix has shown it down, or QUICK_SEEN_TICKS have passed */
        if (quick_kept == 1u && (quick_down || ic__ticks - quick_kept_at >= QUICK_SEEN_TICKS))
            quick_kept = open_now ? 0u : 2u;
        quick_down = 0;
        quick_closed = 0;
        return;
    }
    if (quick_closed)                          /* the press that closed the list */
        return;
    if (!quick_down) {
        quick_down = 1;
        quick_at = ic__ticks;
        opened_by_hold = 0;
    } else if (!opened_by_hold && !open_now && ic__ticks - quick_at >= HOLD_TICKS) {
        opened_by_hold = 1;
        if (ic__launch_count)
            open_list();
        if (quick_kept == 1u) {                /* a hold: the radio never gets this QUICK */
            quick_kept = 0;
            if (!open_now)
                ic__sdk_grab(0);               /* the list did not open (the loader is busy) */
        }
    }
#endif
}

/* The button on FUNCTION page 2: the bottom-right slot, which the radio
 * leaves empty in every mode (its frame is the radio's own, drawn there
 * anyway; only the label is ours). Shown while the FUNCTION screen is on
 * page 2 with no list popup over it (profile [launcher], notes). */
#define FN_X0 386u
#define FN_X1 470u
#define FN_Y0 133u
#define FN_Y1 219u

static int function_page_2(void)
{
#ifdef IC_LAUNCHER_FUNC_SCREEN
    return *(const volatile uint8_t *)IC_LAUNCHER_FUNC_SCREEN == IC_LAUNCHER_FUNC_SCREEN_OPEN
        && *(const volatile uint8_t *)IC_LAUNCHER_FUNC_PAGE == IC_LAUNCHER_FUNC_PAGE_2
#ifdef IC_LAUNCHER_POPUP                    /* none on the IC-9700: whatever opens there closes FUNCTION */
        && *(const volatile uint8_t *)IC_LAUNCHER_POPUP == 0u
#endif
        ;
#else
    return 0;
#endif
}

/* display.flip (the display task): the label goes into the buffer about to
 * be shown, so the page is never seen without it. The radio's own labels:
 * the name 14 pixels high, white, 18 below the slot's top; a grey line
 * under it. */
void ic__text_flip(void);
void ic__text_tick(void);

void ic__launcher_flip(const uint32_t *next)
{
    ic__text_flip();                       /* queued text (text.c): the display task, before the frame is shown */
    if (!ic__launch_count || !next || !*next || !function_page_2())
        return;
    ic_screen_use(*next);
    ic_screen_print(FN_X0 + (FN_X1 - FN_X0 - 70u) / 2u, FN_Y0 + 18u, "MODULE", 2, 0xFFFFu);
    ic_screen_print(FN_X0 + (FN_X1 - FN_X0 - 23u) / 2u, FN_Y0 + 57u, "LIST", 1, 0x7389u);
    ic_screen_use(0);
}

/* touch.event, before the modules' handlers */
void ic__launcher_touch(void)
{
    uint32_t x, y;
    int t = ic_touch(&x, &y);
    int press = t && !touching;
    touching = (uint32_t)t;
#ifdef IC_FU_IN_AREA
    if (ic__fu_screen) {
        updater_touch(t, press, x, y);
        return;
    }
#elif defined(IC_FW_UPDATE)
    if (ic__fu_screen) {
        ic__fu_touch(t, press, t ? x : 0u, t ? y : 0u);
        return;
    }
#endif
    if (hold_grab && !t) {                 /* the finger is up: the radio gets the touch again */
        hold_grab = 0;
        ic__sdk_grab(0);
    }
    if (notice == 3u && !t)
        notice_end();
    if (notice == 2u && press) {           /* a touch takes the notice off; on it, the radio does not see the touch */
        notice_hide();
        notice = 3;                        /* and the modules keep off it until the finger is up */
        if (y >= NOTICE_Y) {
            hold_grab = 1;
            ic__sdk_grab(1);
        }
        return;
    }
    /* the button on FUNCTION page 2: the list opens at the press, and the
     * grab hides this touch from the radio from this measurement on (the
     * radio never sees it; an empty slot does nothing anyway, notes) */
    if (!open_now && press && ic__launch_count && x >= FN_X0 && x < FN_X1 && y >= FN_Y0 && y < FN_Y1
        && function_page_2()) {
        open_list();                       /* grabs the input while the list is shown */
        if (open_now)
            ic_log("launcher.function");
        return;
    }
    if (!open_now || !press)
        return;
    if (COLOUR && x >= 420u) {                 /* the side buttons */
        if (y >= 226u)
            close_list(1);
        else if (y >= 119u && y < 205u)
            turn(1);
        else if (y >= 26u && y < 112u)
            turn(-1);
        return;
    }
    if (COLOUR && x >= 413u)
        return;
    if (!COLOUR && y >= BTN_Y && x >= 352u) {
        close_list(1);
        return;
    }
    if (!COLOUR && y >= BTN_Y && x < 64u) {
        turn(-1);
        return;
    }
    if (!COLOUR && y >= BTN_Y && x >= 72u && x < 132u) {
        turn(1);
        return;
    }
    if (y < ROW_Y || y >= ROW_Y + MAX_ROWS * ROW_H)
        return;
    uint32_t i = ic__launch_page * MAX_ROWS + (y - ROW_Y) / ROW_H;
    if (i < ic__launch_count && allowed(i)) {
        close_list(1);
        pending = i + 1u;
        ic_log(ic__launch_table[i].name);
    }
}

#ifdef IC_DIAL_MAIN_AT
uint32_t ic__dial_count(int which);
static uint32_t dial_last, dial_open;
/* the MULTI dial turns the pages while the list is shown (the input is
 * grabbed, so the firmware does not act on it) */
static void watch_dial(void)
{
    uint32_t now = ic__dial_count(IC_DIAL_MULTI);
    if (!open_now) {
        dial_open = 0;
        return;
    }
    if (!dial_open) {
        dial_open = 1;
        dial_last = now;
        return;
    }
    int d = (int8_t)(uint8_t)(now - dial_last);
    dial_last = now;
    for (; d > 0; d--)
        turn(1);
    for (; d < 0; d++)
        turn(-1);
}
#endif

/* ui.tick: the chosen entry runs here, after the list is closed */
void ic__launcher_tick(void)
{
    ic__text_tick();                       /* ask for a frame while text waits */
    watch_quick();
    notice_tick();
#ifdef IC_DIAL_MAIN_AT
    watch_dial();
#endif
    uint32_t p = pending;
    if (p) {
        pending = 0;
#ifdef IC_LOADER
        ic__loader_choose(p - 1u);
#else
        ic__launch_table[p - 1u].entry();
#endif
    }
}

#ifdef IC_LOADER
/* The SD loader's banner (loader thread): the whole
 * screen, as the list, while a module is stopped, checked and read, or why
 * it was not loaded. Input is grabbed meanwhile (the radio's screen is
 * hidden); taking a module out lets the grab go, so it is taken again at
 * every call. Shown to the user only in ASCII (the SDK font). */
static uint32_t banner_on;
void ic__launcher_banner(const char *what, const char *name, const char *detail, const char *extra)
{
    if (!ic__overlay_ready())
        return;
    notice_end();
    banner_on = 1;
    ic__sdk_grab(1);
    ic__overlay_locked = 0;
    if (COLOUR) {
        /* the radio's style: title bar, a window; a failure has the warning mark */
        int bad = what[0] == 'C';
        ic_ui_panel();
        ic_ui_title("MODULES", 0);
        ic_gfx_fill(30, 60, 420, 150, IC_COL_BG);
        ic_gfx_frame(30, 60, 420, 150, 0, IC_COL_DIALOG_FRAME);
        ic_gfx_frame(31, 61, 418, 148, 0, IC_COL_DIALOG_FRAME);
        uint32_t tx = 50;
        if (bad) {
            ic_gfx_tri(70, 72, 46, 118, 94, 118, IC_COL_TEXT);
            ic_gfx_tri(70, 76, 49, 116, 91, 116, IC_COL_WARN);
            ic_gfx_fill(68, 87, 5, 19, IC_COL_BG);
            ic_gfx_fill(68, 109, 5, 5, IC_COL_BG);
            tx = 110;
        }
        uint32_t x = ic_gfx_text(tx, 80, what, 2, IC_COL_TEXT);
        x = ic_gfx_text(x + 12u, 80, name, 2, IC_COL_TEXT);
        if (!bad)
            ic_gfx_text(x, 80, "...", 2, IC_COL_TEXT);
        ic_gfx_text(tx, 112, detail, 2, bad ? IC_COL_WARN : IC_COL_TEXT_SUB);
        if (extra)
            ic_gfx_text(50, 160, extra, 2, IC_COL_TEXT);
        ic_overlay_window(0, 272);
        ic_overlay_show(1);
        ic__overlay_locked = 1;
        ic_log(what);
        ic_log(detail);
        if (extra)
            ic_log(extra);
        return;
    }
    ic_overlay_background(0xFF000000u);
    ic_overlay_clear();
    ic_overlay_paint(0, 0, 480, 18, 1);
    ic_overlay_print(4, 1, "MODULES", 2, 0);
    uint32_t x = ic_overlay_print(24, 96, what, 2, 1);
    x = ic_overlay_print(x + 12u, 96, name, 2, 1);
    if (what[0] != 'C')                    /* "CANNOT LOAD <name>" is not going on */
        ic_overlay_print(x, 96, "...", 2, 1);
    ic_overlay_print(24, 136, detail, 2, 1);
    if (extra)
        ic_overlay_print(24, 176, extra, 2, 1);
    ic_overlay_window(0, 272);
    ic_overlay_show(1);
    ic__overlay_locked = 1;
    ic_log(what);
    ic_log(detail);
    if (extra)
        ic_log(extra);
}

void ic__launcher_banner_off(void)
{
    if (!banner_on)
        return;
    banner_on = 0;
    ic__overlay_locked = 0;
    ic_overlay_show(0);
    if (touching)
        hold_grab = 1;                     /* let go once the finger is up */
    else
        ic__sdk_grab(0);
    epoch++;                               /* modules redraw their own overlay */
}
#endif

#ifdef IC_FW_UPDATE
/* a whole screen of the updater: the input is its own until ic__launcher_screen_off (again before every screen) */
WITH_UPDATER void ic__launcher_screen(void)
{
    notice_end();
    banner_on = 1;
    hold_grab = 0;                         /* the finger that chose the row is still down: its end is not the grab's */
    ic__sdk_grab(1);
    ic__overlay_locked = 0;
}

/* the touch or key that closed it is not also the radio's: the input is let go when no finger is on the screen */
WITH_UPDATER void ic__launcher_screen_off(void)
{
    if (!banner_on)
        return;
    banner_on = 0;
    ic__text_drop();
    ic__overlay_locked = 0;
    ic_overlay_show(0);
    hold_grab = 1;
    epoch++;
}
#endif

int ic_launcher_open(void) { return open_now || notice; }
uint32_t ic_launcher_epoch(void) { return epoch; }
/* the overlay was set up again (overlay.c): the modules redraw theirs */
void ic__launcher_redraw(void) { epoch++; }
