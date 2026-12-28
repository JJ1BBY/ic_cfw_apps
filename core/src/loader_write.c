/* Core: put core/src/side_loader.c into the stock loader WITHOUT an erase (MIT, see core/LICENSE).
 *
 * The loaders' 64 KB have no spare copy, and the radio's own update erases them before it writes them. This
 * part of a mod built with --loader-setup adds the same bytes by programming only: every bit it writes goes
 * from 1 to 0, in erased flash between the two stages, and the last write is the one bit of the first stage's
 * last jump that makes the new code run. Until that bit is cleared the radio starts as it always did, so the
 * power may go at any moment.
 *
 * With the firmware updater in the build (--fw-update: a protection must not depend on the user finding a menu) it is put in BY ITSELF, once, when the mod has started with a loader that does not have it yet:
 * before any app is read from the card, with the UI task (this one) and the display task away from the flash, a
 * "writing" screen up. Then how to switch sides is shown. The row LOADER SETUP shows that again, or tries again.
 *
 * Without the updater, the row "LOADER SETUP" at the end of the module list (QUICK held):
 *   chosen once          looks only: is the flash the stock loader this was built for (SHA-256), or that plus
 *                        some of our bytes? The screen says so. Nothing is written.
 *   chosen again within ARMED_MS: writes, reads every step back, and stops at the first that is not right.
 * Refused: a loader that is not the expected one, a module in RAM, the radio transmitting.
 * One line for each goes to C:\IC-705\LOADER.TXT (the radio's own folder).
 *
 * The flash is written by the firmware's own three functions (profile [loader_write]), the ones its update
 * uses: "leave the mapped reads" (and make the flash uncached), "program" (up to a page), "map it again".
 * Runs in ui.tick, as the side mark's writer in side_switch.c does: the task that reads the fonts in the
 * flash is this one, so it does not read them meanwhile.
 *
 * ic__lw_code (our bytes) and ic__lw_stock (the SHA-256 of the user's stock loaders) come from the build
 * (tools/ic705mod/split.py): no byte of the stock firmware is in here. */
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"
#include "ic_sha256.h"
#include "loader_write.h"

#define FLASH     0x18000000u
#define BLOCK     0x10000u
#define JUMP      IC_LW_JUMP                 /* the first stage's last instruction; its target word follows */
#define JUMP_OLD  0xE51FF004u                /* LDR PC, [PC, #-4]: the word behind it */
#define JUMP_NEW  0xE51FF000u                /* LDR PC, [PC, #0]: the word after that one */
#define CODE_AT   0x1000u                    /* tools/ic705mod/sideloader.py PAYLOAD_AT */
#define STAGE2    0x4000u                    /* ... STAGE2: erased flash between CODE_AT and here in the stock loader */
#define PAGE      64u                        /* words */
#define SHOW_MS   8000u
#define ARMED_MS  60000u

extern const uint32_t ic__lw_code[], ic__lw_words;
extern const uint8_t ic__lw_stock[32];
extern volatile int32_t ic__sd_loaded;
extern volatile uint32_t ic__loader_busy, ic__overlay_locked;
extern const char ic__cfw_info[];
int ic__overlay_ready(void);
void ic__launcher_banner(const char *what, const char *name, const char *detail, const char *extra);
void ic__launcher_banner_off(void);

enum { STOCK = LW_STOCK, PART, DONE, OTHER, OLDER };
enum { R_NONE = LW_NONE, R_LOOKED, R_WRITTEN, R_ALREADY, R_OTHER, R_MODULE, R_TX, R_FAILED };
static const char *const state_name[] = {"STOCK", "PART", "DONE", "OTHER", "OLDER"};
static const char *const result_name[] = {"NONE", "LOOKED", "WRITTEN", "ALREADY", "REFUSED_OTHER_LOADER",
                                          "REFUSED_MODULE_LOADED", "REFUSED_TRANSMITTING", "FAILED"};

volatile uint32_t ic__lw_asked, ic__lw_result, ic__lw_step, ic__lw_programs, ic__lw_before, ic__lw_after;
volatile uint32_t ic__lw_armed, ic__lw_shown, ic__lw_log;   /* log: 0 nothing, 1 to write, 2 thread runs, 3 written, 4 gave up */
static uint32_t last_ms;
#ifndef IC_FW_UPDATE
static uint32_t armed_at, shown_at;
#endif

static uint32_t now_ms(void) { return *(volatile uint32_t *)IC_MS_COUNTER; }
static uint32_t flash_word(uint32_t at) { return *(volatile const uint32_t *)(FLASH + at); }

/* ---- what is there ---- */
static void add_ff(struct ic_sha256 *s, uint32_t bytes)
{
    static const uint32_t ff[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
    for (; bytes >= sizeof ff; bytes -= sizeof ff)
        ic_sha256_update(s, ff, sizeof ff);
    ic_sha256_update(s, ff, bytes);
}

/* Another version of our code between CODE_AT and STAGE2: its mark "ICSL", and behind the mark the sum its own stub
 * checks before it runs (tools/ic705mod/sideloader.py compile_code), over everything up to the erased rest. */
static uint32_t whole_code(const volatile uint32_t *f)
{
    uint32_t i = CODE_AT / 4u, end = STAGE2 / 4u, sum = 0;
    while (i < CODE_AT / 4u + 0x100u && !(f[i] == 0x4C534349u && f[i + 1u] == 0x31u))
        i++;
    if (i == CODE_AT / 4u + 0x100u)
        return 0;
    uint32_t want = f[i + 2u];
    while (end > i && f[end - 1u] == 0xFFFFFFFFu)
        end--;
    for (i += 4u; i < STAGE2 / 4u && i < end + 4u; i++) {
        sum = (sum << 1 | sum >> 31) ^ f[i];
        if (i + 1u >= end && sum == want)
            return 1;
    }
    return 0;
}

/* The whole 64 KB, with the places of our bytes taken as the stock loader has them: the stock one? And our
 * places: every bit still to be 1 is 1? `block`: the flash, or a DAT's in RAM. */
uint32_t ic__lw_look(const void *block)
{
    const uint8_t *f = block;
    const volatile uint32_t *w = block;
    uint32_t jump = w[JUMP / 4u], to = w[JUMP / 4u + 2u];
    static const uint32_t old = JUMP_OLD;
    struct ic_sha256 s;
    uint8_t sum[32];
    ic_sha256_init(&s);
    ic_sha256_update(&s, f, JUMP);
    ic_sha256_update(&s, &old, 4);
    ic_sha256_update(&s, f + JUMP + 4u, 4);
    add_ff(&s, 4);
    ic_sha256_update(&s, f + JUMP + 12u, CODE_AT - JUMP - 12u);
    add_ff(&s, STAGE2 - CODE_AT);
    ic_sha256_update(&s, f + STAGE2, BLOCK - STAGE2);
    ic_sha256_final(&s, sum);
    for (uint32_t i = 0; i < 32u; i++)
        if (sum[i] != ic__lw_stock[i])
            return OTHER;
    uint32_t all = to == FLASH + CODE_AT, none = to == 0xFFFFFFFFu, fits = !(~to & (FLASH + CODE_AT));
    for (uint32_t i = 0; i < (STAGE2 - CODE_AT) / 4u; i++) {
        uint32_t v = w[CODE_AT / 4u + i], want = i < ic__lw_words ? ic__lw_code[i] : 0xFFFFFFFFu;
        fits &= !(~v & want) && (i < ic__lw_words || v == 0xFFFFFFFFu);
        all &= v == want;
        none &= v == 0xFFFFFFFFu;
    }
    if (jump == JUMP_NEW)
        return all ? DONE : to == FLASH + CODE_AT && whole_code(w) ? OLDER : OTHER;
    return jump != JUMP_OLD || !fits ? OTHER : none ? STOCK : PART;
}

static uint32_t look(void) { return ic__lw_look((const void *)FLASH); }

/* ---- writing ---- */
/* `n` words within one page; only bits that are 1 and shall be 0 are sent. The firmware's program function sends
 * at least two words and reads up to one behind its data: the buffer is a little longer, all ones. */
static int put(uint32_t at, const uint32_t *want, uint32_t n)
{
    uint32_t buf[PAGE + 2u];
    for (uint32_t tries = 0; tries < 3u; tries++) {
        uint32_t left = 0;
        for (uint32_t i = 0; i < PAGE + 2u; i++)
            buf[i] = 0xFFFFFFFFu;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t w = flash_word(at + 4u * i);
            if (~w & want[i])
                return 0;                    /* a bit is 0 that must be 1: only an erase could mend it */
            buf[i] = want[i] | ~w;
            left |= w ^ want[i];
        }
        if (!left)
            return 1;
        ic__lw_programs++;
        ((void (*)(void))IC_LW_ENTER)();
        ((void (*)(uint32_t, const uint32_t *, uint32_t))IC_LW_PROGRAM)(at, buf, n < 2u ? 8u : 4u * n);
        ((void (*)(void))IC_LW_LEAVE)();
        __asm__ volatile("dsb\n isb" ::: "memory");
    }
    for (uint32_t i = 0; i < n; i++)
        if (flash_word(at + 4u * i) != want[i])
            return 0;
    return 1;
}

/* our code, then the word that points to it, then the whole block looked at again, then the one bit */
static int install(void)
{
    static const uint32_t to = FLASH + CODE_AT, jump = JUMP_NEW;
    ic__lw_step = 1;
    for (uint32_t i = 0; i < ic__lw_words; i += PAGE)
        if (!put(CODE_AT + 4u * i, ic__lw_code + i, ic__lw_words - i < PAGE ? ic__lw_words - i : PAGE))
            return 0;
    ic__lw_step = 2;
    if (!put(JUMP + 8u, &to, 1))
        return 0;
    ic__lw_step = 3;
    if (look() != PART || flash_word(JUMP + 8u) != to)
        return 0;
    for (uint32_t i = 0; i < ic__lw_words; i++)
        if (flash_word(CODE_AT + 4u * i) != ic__lw_code[i])
            return 0;
    ic__lw_step = 4;
    if (!put(JUMP, &jump, 1))
        return 0;
    ic__lw_step = 5;
    return look() == DONE;
}

/* ---- the screen and the record ---- */
#ifndef IC_FW_UPDATE
static void show(const char *a, const char *b, const char *c, const char *d, int bad)
{
    const char *line[4] = {a, b, c, d};
    ic__launcher_banner("LOADER", "SETUP", a, 0);        /* the grab, the layer; then our own text over it */
    ic__overlay_locked = 0;
    if (ic_gfx_colors() > 2) {
        ic_gfx_fill(0, 24, 480, 248, IC_COL_BG);         /* under the list's title bar */
        ic_gfx_text(12, 40, "LOADER SETUP", 2, IC_COL_TEXT_SUB);
        for (uint32_t i = 0; i < 4u; i++)
            if (line[i])
                ic_gfx_text(12, 88u + 40u * i, line[i], 2, i ? IC_COL_TEXT : bad ? IC_COL_WARN : IC_COL_SELECT);
    } else {
        ic_overlay_clear();
        for (uint32_t i = 0; i < 4u; i++)
            if (line[i])
                ic_overlay_print(12, 52u + 48u * i, line[i], 2, 1);
    }
    ic_overlay_window(0, 272);
    ic_overlay_show(1);
    ic__overlay_locked = 1;
    ic__lw_shown = 1;
    shown_at = now_ms();
}

#endif

static char *put_s(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

static char *put_u(char *p, uint32_t v)
{
    char tmp[10];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    while (n)
        *p++ = tmp[--n];
    return p;
}

static void log_thread(void *arg)
{
    (void)arg;
    char line[192], *p = line;
    p = put_s(p, "LOADER 1 RESULT=");
    p = put_s(p, result_name[ic__lw_result]);
    p = put_s(p, " STEP=");
    p = put_u(p, ic__lw_step);
    p = put_s(p, " BEFORE=");
    p = put_s(p, state_name[ic__lw_before]);
    p = put_s(p, " AFTER=");
    p = put_s(p, state_name[ic__lw_after]);
    p = put_s(p, " PROGRAMS=");
    p = put_u(p, ic__lw_programs);
    p = put_s(p, " CFW=");
    p = put_s(p, ic__cfw_info + 4);
    p = put_s(p, "\r\n");
    for (int tries = 0; tries < 10; tries++) {
        int h = ic_file_open("C:\\IC-705\\LOADER.TXT", 2);
        if (h < 0)
            h = ic_file_open("C:\\IC-705\\LOADER.TXT", 1);
        if (h >= 0) {
            int n = ic_file_write(h, line, (uint32_t)(p - line));
            ic_file_close(h);
            if (n == (int)(p - line)) {
                ic__lw_log = 3;
                return;
            }
        }
        ic_sleep_ms(1000);
    }
    ic__lw_log = 4;
}

#ifdef IC_FW_UPDATE
/* ---- with the firmware updater: by itself at the start, and the row ---- */
#define ON_MS    3000u                       /* the radio has been on (its UI task has run) this long */
volatile uint32_t ic__lw_settled;            /* the loader's thread (sdk/src/loader.c) waits for it before any app is read */
volatile uint32_t ic__lw_may;                /* set by it: the overlay and the text's memory are there */
static uint32_t on_since, asked_once;

/* one try, in ui.tick: nobody else reads the flash meanwhile. Returns LW_* */
static uint32_t try_it(void)
{
    ic__lw_step = ic__lw_programs = 0;
    ic__lw_before = ic__lw_after = look();
    if (ic__lw_before == OTHER)
        return R_OTHER;
    if (ic__lw_before == DONE || ic__lw_before == OLDER)
        return R_ALREADY;
    if (ic__fu_colour())
        ic__fu_still_loader();
    uint32_t ok = 0;
    if (ic__fu_display_hold(1))
        ok = (uint32_t)install();
    ic__fu_display_hold(0);
    ic__lw_after = look();
    ic__lw_log = 1;
    return ok ? R_WRITTEN : R_FAILED;
}

void ic__lw_tick(void)
{
    uint32_t t = now_ms(), gone = t - last_ms >= 1000u;
    last_ms = t;
#ifdef IC_RADIO_POWER
    gone |= *(volatile uint8_t *)IC_RADIO_POWER == IC_RADIO_POWER_OFF;
#endif
    if (gone || !on_since)
        on_since = t ? t : 1u;
    if (ic__lw_log == 1u && ic__lw_settled) {    /* the card's own start is over by then, or it has none */
        ic__lw_log = 2;
        if (!ic_thread_start(log_thread, 0, 2048))
            ic__lw_log = 4;
    }
    if (ic__fu_screen || ic__fu_save_step || gone || !ic__overlay_ready())
        return;
    if (!ic__lw_settled) {
        if (asked_once) {                        /* its screen was closed */
            ic__lw_settled = 1;
            return;
        }
        if (!ic__lw_may || t - on_since < ON_MS || ic__fu_sending())
            return;
        asked_once = 1;
        ic__lw_result = try_it();
        if (ic__lw_result != R_ALREADY && ic__fu_colour())
            ic__fu_show_loader((int)ic__lw_result);
        return;
    }
    if (ic__lw_asked && ic__lw_log != 2u) {      /* the row LOADER SETUP */
        ic__lw_asked = 0;
        uint32_t there = look();
        if (there != DONE && there != OLDER && (ic__sd_loaded >= 0 || ic__loader_busy))
            ic__lw_result = R_MODULE;
        else if (there != DONE && there != OLDER && ic__fu_sending())
            ic__lw_result = R_TX;
        else
            ic__lw_result = try_it();
        ic__fu_show_loader((int)ic__lw_result);
    }
}

/* the launcher (ui.tick): the row was chosen */
void ic__lw_choose(void) { ic__lw_asked = 1; }

#else
static void chosen(uint32_t t)
{
    uint32_t armed = ic__lw_armed && t - armed_at < ARMED_MS;
    ic__lw_armed = 0;
    ic__lw_step = ic__lw_programs = 0;
    ic__lw_before = ic__lw_after = look();
    if (ic__lw_before >= OTHER) {
        ic__lw_result = R_OTHER;
        show("NOT THE LOADER THIS IS MADE FOR", "NOTHING WAS WRITTEN", 0, 0, 1);
    } else if (ic__lw_before == DONE) {
        ic__lw_result = R_ALREADY;
        show("ALREADY IN: THE LOADER IS COMPLETE", "NOTHING WAS WRITTEN", 0, 0, 0);
    } else if (ic__sd_loaded >= 0 || ic__loader_busy) {
        ic__lw_result = R_MODULE;
        show("A MODULE IS IN MEMORY", "NOTHING WAS WRITTEN", "SWITCH THE RADIO OFF AND ON,", "THEN CHOOSE THIS FIRST", 1);
    } else if (*(const volatile uint8_t *)IC_RADIO_TX_STATE) {
        ic__lw_result = R_TX;
        show("THE RADIO IS TRANSMITTING", "NOTHING WAS WRITTEN", 0, 0, 1);
    } else if (!armed) {
        ic__lw_result = R_LOOKED;
        ic__lw_armed = 1;
        armed_at = t;
        show(ic__lw_before == PART ? "CHECK OK: STOCK LOADER, PART IN" : "CHECK OK: STOCK LOADER",
             "NOTHING IS WRITTEN YET", "TO WRITE: CHOOSE THIS ROW AGAIN", "WITHIN 60 SECONDS", 0);
    } else {
        uint32_t ok = (uint32_t)install();
        ic__lw_after = look();
        ic__lw_result = ok ? R_WRITTEN : R_FAILED;
        if (ok)
            show("DONE: WRITTEN AND READ BACK", "HOLD POWER 6 S WHILE DC COMES ON:", "THE OTHER SIDE STARTS", 0, 0);
        else
            show("STOPPED: A WRITE DID NOT READ BACK", flash_word(JUMP) == JUMP_OLD ? "THE STOCK LOADER STILL STARTS IT" :
                 "DO NOT SWITCH OFF. TELL THE MAKER", "SEE LOADER.TXT ON THE CARD", 0, 1);
    }
    ic__lw_log = 1;
}

/* the launcher (ui.tick): the row was chosen */
void ic__lw_choose(void) { ic__lw_asked = 1; }

/* every ui.tick (ic__loader_tick) */
void ic__lw_tick(void)
{
    uint32_t t = now_ms();
    if (t - last_ms >= 1000u)                /* the radio was off: a look before that is no longer an answer */
        ic__lw_armed = 0;
    last_ms = t;
    if (ic__lw_shown && t - shown_at >= SHOW_MS) {
        ic__lw_shown = 0;
        ic__launcher_banner_off();
    }
    if (ic__lw_log == 1u) {
        ic__lw_log = 2;
        if (!ic_thread_start(log_thread, 0, 2048))
            ic__lw_log = 4;
    }
    if (ic__lw_asked && ic__lw_log != 2u && ic__overlay_ready()) {
        ic__lw_asked = 0;
        chosen(t);
    }
}
#endif
