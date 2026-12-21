/* Core: "boot the other side next time" by holding POWER at power-on
 * (MIT, see core/LICENSE). Parameters come from the firmware profile as
 * IC_SS_* macros. Runs in the key-scan task, before the modules.
 *
 * The first form (MENU + EXIT held at power-on) did not work on a radio
 * (2026-12-03): that combination starts the firmware's own touch screen
 * calibration (manual 15-5; the check at 0x2007AEAC). POWER is a pin of the
 * main CPU, read here directly (IC_SS_POWER_AT / _BIT: P8_7 since 2026-12-10;
 * the first choice P3_9 never moved on a radio).
 *
 * The second form counted key scans (8 000, about 5 s in the emulator) and did
 * not work on a radio either (2026-12-09: POWER held until the radio was up and
 * its audio was heard). The scans run inside the firmware's UI loop, so their
 * rate falls whenever the loop is busy, as at start-up (2026-12-09). Now the hold is measured in milliseconds, from the
 * firmware's own counter (IC_SS_MS_AT, stepped by its 1 kHz OS timer
 * interrupt), and is short enough for "hold it until the radio is up":
 *
 *   POWER is down at the first key scan after start-up (the scans start some
 *   seconds after power-on, so a normal press to switch on is over by then),
 *   stays down at least IC_SS_HOLD_MS more, and is let go before IC_SS_MAX_MS.
 *   The switch is made at the moment it is let go. A line that never goes up
 *   never switches; pressing POWER later never switches.
 *
 * A record: when POWER is seen down at the first scan or within IC_SS_MAX_MS
 * after it, one line goes to C:\IC-705\SIDESW.TXT (appended) from a short
 * thread, once the outcome is known: when the first scan came, whether POWER
 * was down then, how long it was held, how many scans saw it, and the result.
 * A normal start-up (POWER let go before the first scan, not pressed in the
 * next 30 s) writes nothing.
 *
 * Three settings for a radio whose firmware differs (the IC-7300);
 * none is set for the IC-705:
 *   IC_SS_MARKER_AT  the 16 bytes to write are read from this address (the
 *                    loader's own version mark in the flash) instead of being
 *                    held here.
 *   IC_SS_DONE_FLAG  a byte the firmware's own update sets after it writes the
 *                    mark; then the next switch-off resets the CPU through the
 *                    loader (the IC-7300's "off" is a sleep, not a reset). Set as
 *                    the update does; but the resident part does not wait for
 *                    the switch-off: once the record is written it resets the CPU
 *                    by the watchdog itself, as the firmware's update restarts the
 *                    radio when it is done (the manual: "自動的に再起動"). On a
 *                    radio (1.43B.08, 2026-12-21) the switch-off after a switch
 *                    stayed on its "power off" message: the watchdog reset of the
 *                    sleep loop (0x20029A9C) did not come [G: the clock it counts
 *                    is slowed or stopped in the sleep; the emulator does not slow it].
 *   IC_SS_REARM_MS   the radio's "off" keeps the resident part in RAM: when
 *                    ui.tick has not run for this long (the UI loop stops while
 *                    the radio is off), the next tick is taken as the first
 *                    scan of a new power-on. */
#include <stdint.h>
#include "ic705.h"

typedef void (*write_marker_fn)(uint32_t to_side_b, const char *marker);

#ifdef IC_SS_MARKER_AT
#define marker ((const char *)IC_SS_MARKER_AT)
#else
static const char marker[16] = IC_SS_MARKER;
#endif
#ifdef IC_SS_REARM_MS
volatile uint32_t ic__ss_last_ms;    /* ms counter at the last tick */
volatile uint32_t ic__ss_rearms;     /* new power-ons seen (ticks after a stop of IC_SS_REARM_MS or more) */
#endif
#ifdef IC_CFW_VERSION
/* The version on the radio's own screens: the build points the
 * start-up screen at ic__cfw_boot and the Version screen's Main CPU value at ic__cfw_info + 4. */
const char ic__cfw_info[] = IC_CFW_VERSION;
#endif
#ifdef IC_CFW_BOOT
const char ic__cfw_boot[] = IC_CFW_BOOT;
#endif
/* 0 before the first scan, 1 held, 2 switched, 3 over (not held at the first scan,
 * let go too early, held too long) */
volatile uint32_t ic__ss_state;
volatile uint32_t ic__ss_held;       /* scans that saw POWER down while held from the first scan */
volatile uint32_t ic__ss_t0;         /* ms counter at the first scan */
volatile uint32_t ic__ss_held_ms;    /* how long it was held after the first scan (at let go, or the limit) */
volatile uint32_t ic__ss_first_down; /* POWER down at the first scan */
volatile uint32_t ic__ss_seen_later; /* not down at the first scan, but down within the window after it */
volatile uint32_t ic__ss_result;     /* 0 none yet, 1 switched, 2 too short, 3 too long, 4 not held at the first scan */
volatile uint32_t ic__ss_on_a;       /* the side it ran from: 1 = A */
volatile uint32_t ic__ss_log;        /* 0 nothing, 1 to write, 2 thread started, 3 written, 4 gave up */

static int power_down(void)
{
    return !((*(volatile uint16_t *)IC_SS_POWER_AT >> IC_SS_POWER_BIT) & 1u);   /* the pin reads low while held */
}

static uint32_t now_ms(void)
{
    return *(volatile uint32_t *)IC_SS_MS_AT;
}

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
    static const char *const result[] = {"NONE", "SWITCHED", "TOO_SHORT", "TOO_LONG", "NOT_HELD_AT_FIRST_SCAN"};
    char line[208], *p = line;
    p = put_s(p, "SIDESW 2 FIRST_SCAN_MS=");
    p = put_u(p, ic__ss_t0);
    p = put_s(p, " DOWN_AT_FIRST=");
    p = put_u(p, ic__ss_first_down);
    p = put_s(p, " HELD_MS=");
    p = put_u(p, ic__ss_held_ms);
    p = put_s(p, " SCANS=");
    p = put_u(p, ic__ss_held);
    p = put_s(p, " SEEN_LATER=");
    p = put_u(p, ic__ss_seen_later);
    p = put_s(p, " FROM=");
    p = put_s(p, ic__ss_on_a ? "A" : "B");
    p = put_s(p, " RESULT=");
    p = put_s(p, result[ic__ss_result <= 4u ? ic__ss_result : 0u]);
#ifdef IC_CFW_VERSION
    p = put_s(p, " CFW=");
    p = put_s(p, ic__cfw_info + 4);                  /* "1.40A.25.67ec": without "CFW " */
#endif
    p = put_s(p, "\r\n");
    for (int tries = 0; tries < 30; tries++) {       /* the card may not be mounted yet */
        int h = ic_file_open("C:\\IC-705\\SIDESW.TXT", 2);
        if (h < 0)
            h = ic_file_open("C:\\IC-705\\SIDESW.TXT", 1);
        if (h >= 0) {
            int n = ic_file_write(h, line, (uint32_t)(p - line));
            ic_file_close(h);
            if (n == (int)(p - line)) {
                ic__ss_log = 3;
                return;
            }
        }
        ic_sleep_ms(2000);
    }
    ic__ss_log = 4;
}

#ifdef IC_PIN_LOG
/* A diagnostic build (--pin-log): every pin
 * of the main CPU's ports (PPR0..PPR11), the 8 A/D results and one firmware
 * word (IC_PIN_LOG_WATCH), sampled at every key scan from the first scan for
 * IC_PIN_LOG_MS; their values at the start and the end, and every change with
 * its time (a pin's first 6, an A/D channel's first 12 moves of more than
 * 1/32 of the scale, the word's first 20) go to C:\IC-705\PINS.TXT at every
 * start-up. To find which pin POWER (or any key) is on a radio: start once
 * normally, once with the key held. */
#define PL_PORTS 12u
#define PL_ADC 8u
#define PL_EV 320u
struct pl_ev { uint32_t ms; uint8_t kind, idx; uint16_t val; };
static struct pl_ev pl_ev[PL_EV];
static uint32_t pl_nev, pl_lost, pl_state, pl_t0, pl_tend, pl_scans;
static uint16_t pl_first[PL_PORTS], pl_last[PL_PORTS], pl_afirst[PL_ADC], pl_alast[PL_ADC];
static uint8_t pl_cnt[PL_PORTS][16], pl_acnt[PL_ADC];
static uint32_t pl_wfirst, pl_wlast, pl_wcnt;
volatile uint32_t ic__pl_log;        /* 0, 1 to write, 2 thread started, 3 written, 4 gave up */

static uint16_t pl_port(uint32_t n) { return *(volatile uint16_t *)(0xFCFE3200u + 4u * n); }
static uint16_t pl_adc(uint32_t c) { return *(volatile uint16_t *)(0xE8005800u + 2u * c); }
static uint32_t pl_word(void) { return *(volatile uint32_t *)IC_PIN_LOG_WATCH; }

static void pl_add(uint32_t ms, uint8_t kind, uint8_t idx, uint16_t val)
{
    if (pl_nev < PL_EV)
        pl_ev[pl_nev++] = (struct pl_ev){ms, kind, idx, val};
    else
        pl_lost++;
}

static void pl_tick(uint32_t t)
{
    if (pl_state == 2)
        return;
    if (pl_state == 0) {
        pl_state = 1;
        pl_t0 = t;
        for (uint32_t n = 0; n < PL_PORTS; n++)
            pl_first[n] = pl_last[n] = pl_port(n);
        for (uint32_t c = 0; c < PL_ADC; c++)
            pl_afirst[c] = pl_alast[c] = pl_adc(c);
        pl_wfirst = pl_wlast = pl_word();
        return;
    }
    pl_scans++;
    for (uint32_t n = 0; n < PL_PORTS; n++) {
        uint16_t v = pl_port(n), d = (uint16_t)(v ^ pl_last[n]);
        if (!d)
            continue;
        for (uint32_t b = 0; b < 16u; b++)
            if (d >> b & 1u) {
                if (pl_cnt[n][b] < 6u)
                    pl_add(t - pl_t0, 'P', (uint8_t)(n << 4 | b), (uint16_t)(v >> b & 1u));
                if (pl_cnt[n][b] < 255u)
                    pl_cnt[n][b]++;
            }
        pl_last[n] = v;
    }
    for (uint32_t c = 0; c < PL_ADC; c++) {
        uint16_t v = pl_adc(c);
        int32_t d = (int32_t)v - (int32_t)pl_alast[c];
        if (d > 0x800 || d < -0x800) {
            if (pl_acnt[c] < 12u)
                pl_add(t - pl_t0, 'A', (uint8_t)c, v);
            if (pl_acnt[c] < 255u)
                pl_acnt[c]++;
            pl_alast[c] = v;
        }
    }
    uint32_t w = pl_word();
    if (w != pl_wlast) {
        if (pl_wcnt < 20u)
            pl_add(t - pl_t0, 'W', 0, (uint16_t)w);
        pl_wcnt++;
        pl_wlast = w;
    }
    if (t - pl_t0 >= IC_PIN_LOG_MS) {
        pl_state = 2;
        pl_tend = t - pl_t0;
        ic__pl_log = 1;
    }
}

static char *put_h(char *p, uint32_t v, int digits)
{
    while (digits--)
        *p++ = "0123456789ABCDEF"[v >> (4 * digits) & 15u];
    return p;
}

static int pl_write(int h, const char *line, char *end)
{
    return ic_file_write(h, line, (uint32_t)(end - line)) == (int)(end - line);
}

static char *pl_ports(char *p, const uint16_t *v)
{
    for (uint32_t n = 0; n < PL_PORTS; n++) {
        *p++ = ' '; *p++ = 'P';
        p = put_u(p, n);
        *p++ = '=';
        p = put_h(p, v[n], 4);
    }
    return p;
}

static char *pl_adcs(char *p, const uint16_t *v, uint32_t w)
{
    for (uint32_t c = 0; c < PL_ADC; c++) {
        *p++ = ' '; *p++ = 'A';
        p = put_u(p, c);
        *p++ = '=';
        p = put_h(p, v[c], 4);
    }
    p = put_s(p, " W=");
    return put_h(p, w, 8);
}

static void pl_thread(void *arg)
{
    (void)arg;
    static char line[640];
    for (int tries = 0; tries < 30; tries++) {       /* the card may not be mounted yet */
        int h = ic_file_open("C:\\IC-705\\PINS.TXT", 2);
        if (h < 0)
            h = ic_file_open("C:\\IC-705\\PINS.TXT", 1);
        if (h < 0) {
            ic_sleep_ms(2000);
            continue;
        }
        int ok = 1;
        char *p = line;
        p = put_s(p, "PINS 1");
#ifdef IC_CFW_VERSION
        p = put_s(p, " CFW=");
        p = put_s(p, ic__cfw_info + 4);
#endif
        p = put_s(p, " FIRST_SCAN_MS=");
        p = put_u(p, pl_t0);
        p = put_s(p, " FROM=");
        p = put_s(p, ic__ss_on_a ? "A" : "B");
        p = put_s(p, " SPAN_MS=");
        p = put_u(p, pl_tend);
        p = put_s(p, " SCANS=");
        p = put_u(p, pl_scans);
        p = put_s(p, " EVENTS=");
        p = put_u(p, pl_nev);
        p = put_s(p, " LOST=");
        p = put_u(p, pl_lost);
        p = put_s(p, "\r\n");
        ok &= pl_write(h, line, p);
        p = put_s(line, "START");
        p = pl_ports(p, pl_first);
        p = put_s(p, "\r\n");
        ok &= pl_write(h, line, p);
        p = put_s(line, "START");
        p = pl_adcs(p, pl_afirst, pl_wfirst);
        p = put_s(p, "\r\n");
        ok &= pl_write(h, line, p);
        for (uint32_t i = 0; i < pl_nev && ok; i++) {
            const struct pl_ev *e = &pl_ev[i];
            p = put_s(line, "EV ");
            p = put_u(p, e->ms);
            *p++ = ' ';
            if (e->kind == 'P') {
                *p++ = 'P';
                p = put_u(p, (uint32_t)e->idx >> 4);
                *p++ = '_';
                p = put_u(p, e->idx & 15u);
                *p++ = '=';
                p = put_u(p, e->val);
            } else if (e->kind == 'A') {
                *p++ = 'A';
                p = put_u(p, e->idx);
                *p++ = '=';
                p = put_h(p, e->val, 4);
            } else {
                p = put_s(p, "W=");
                p = put_h(p, e->val, 4);
            }
            p = put_s(p, "\r\n");
            ok &= pl_write(h, line, p);
        }
        p = put_s(line, "END");
        p = pl_ports(p, pl_last);
        p = put_s(p, "\r\n");
        ok &= pl_write(h, line, p);
        p = put_s(line, "END");
        p = pl_adcs(p, pl_alast, pl_wlast);
        p = put_s(p, "\r\n");
        ok &= pl_write(h, line, p);
        p = put_s(line, "COUNT");               /* pins that changed, and how often (255: 255 or more) */
        for (uint32_t n = 0; n < PL_PORTS; n++)
            for (uint32_t b = 0; b < 16u; b++)
                if (pl_cnt[n][b] && p < line + sizeof line - 16) {
                    *p++ = ' '; *p++ = 'P';
                    p = put_u(p, n);
                    *p++ = '_';
                    p = put_u(p, b);
                    *p++ = ':';
                    p = put_u(p, pl_cnt[n][b]);
                }
        p = put_s(p, "\r\n");
        ok &= pl_write(h, line, p);
        p = put_s(line, "COUNT");
        for (uint32_t c = 0; c < PL_ADC; c++) {
            *p++ = ' '; *p++ = 'A';
            p = put_u(p, c);
            *p++ = ':';
            p = put_u(p, pl_acnt[c]);
        }
        p = put_s(p, " W:");
        p = put_u(p, pl_wcnt);
        p = put_s(p, "\r\n\r\n");
        ok &= pl_write(h, line, p);
        ic_file_close(h);
        ic__pl_log = ok ? 3 : 4;
        return;
    }
    ic__pl_log = 4;
}
#endif

static void finish(uint32_t result, uint32_t state)
{
    ic__ss_result = result;
    ic__ss_state = state;
    if (ic__ss_first_down || ic__ss_seen_later)
        ic__ss_log = 1;
}

#ifdef IC_SS_DONE_FLAG
/* The watchdog reset, as the firmware's own (0x20052D48, its restart after an update; RZ/A1H
 * manual 12): interrupts off, WRCSR RSTE = 1, WTCNT near the end, WTCSR watchdog mode and count.
 * The loader then starts the side the mark names. */
volatile uint32_t ic__ss_restarts;                /* the emulator's tests: the reset was asked */
static void restart_now(void)
{
    ic__ss_restarts++;
    __asm__ volatile("cpsid i" ::: "memory");
    *(volatile uint16_t *)0xFCFE0004u = 0x5A5Fu;  /* WRCSR: reset on overflow */
    *(volatile uint16_t *)0xFCFE0002u = 0x5AFEu;  /* WTCNT */
    *(volatile uint16_t *)0xFCFE0000u = 0xA57Fu;  /* WTCSR: watchdog mode, counting */
    for (;;)
        ;
}
#endif

/* Returns nonzero when the modules must not run (a switch was made). */
int ic__core_tick(uint32_t ticks)
{
    (void)ticks;
    uint32_t t = now_ms();
#ifdef IC_PIN_LOG
    pl_tick(t);
    if (ic__pl_log == 1) {
        ic__pl_log = 2;
        if (!ic_thread_start(pl_thread, 0, 2048))
            ic__pl_log = 4;
    }
#endif
#ifdef IC_SS_REARM_MS
    {
        uint32_t gap = t - ic__ss_last_ms;
        ic__ss_last_ms = t;
        /* switched (state 2) stays so: the modules stay off until the reset. A record still to be
         * written (log 1, 2) is not dropped: the new power-on is then decided without one. */
        if (ic__ss_state != 0 && ic__ss_state != 2 && gap >= IC_SS_REARM_MS) {
            ic__ss_rearms++;
            ic__ss_state = 0;
            ic__ss_held = ic__ss_held_ms = ic__ss_first_down = ic__ss_seen_later = ic__ss_result = 0;
            if (ic__ss_log >= 3)
                ic__ss_log = 0;
        }
    }
#endif
    if (ic__ss_log == 1) {
        ic__ss_log = 2;
        if (!ic_thread_start(log_thread, 0, 2048))
            ic__ss_log = 4;
    }
#ifdef IC_SS_DONE_FLAG
    if (ic__ss_state == 2 && ic__ss_log >= 3) {    /* switched, the record written (or given up) */
        /* 1.5 s more: the card's file system writes it out after the close (the emulator,
         * 2026-12-21: reset at once, the SWITCHED line was not on the card) */
        static uint32_t written_at;
        if (!written_at)
            written_at = t ? t : 1u;
        else if (t - written_at >= 1500u)
            restart_now();
    }
#endif
    if (ic__ss_state == 0) {                      /* the first scan */
        ic__ss_t0 = t;
        ic__ss_on_a = *(volatile uint8_t *)IC_SS_SIDE_FLAG;
        if (power_down()) {
            ic__ss_first_down = 1;
            ic__ss_held = 1;
            ic__ss_state = 1;
        } else {
            ic__ss_result = 4;
            ic__ss_state = 3;
        }
        return 0;
    }
    if (ic__ss_state == 1) {
        uint32_t held = t - ic__ss_t0;
        if (power_down()) {
            ic__ss_held++;
            if (held > IC_SS_MAX_MS) {
                ic__ss_held_ms = held;
                finish(3, 3);                     /* down for too long: not taken as the key */
            }
            return 0;
        }
        ic__ss_held_ms = held;
        if (held < IC_SS_HOLD_MS) {
            finish(2, 3);                         /* let go too early */
            return 0;
        }
        /* running from side A (flag 1): write the side-B marker; from B: erase it */
        ((write_marker_fn)IC_SS_WRITE_MARKER)(ic__ss_on_a, marker);
#ifdef IC_SS_DONE_FLAG
        *(volatile uint8_t *)IC_SS_DONE_FLAG = 1;   /* as the firmware's update: reset at the next switch-off */
#endif
        finish(1, 2);
        return 1;
    }
    /* decided: the record of a POWER press soon after the first scan (it was not
     * down at the first scan: the press came late, or the pin read high then) */
    if (ic__ss_result == 4 && !ic__ss_seen_later && ic__ss_log == 0 && t - ic__ss_t0 <= IC_SS_MAX_MS
            && power_down()) {
        ic__ss_seen_later = 1;
        ic__ss_held_ms = t - ic__ss_t0;           /* here: when it was first seen, after the first scan */
        ic__ss_log = 1;
    }
    return ic__ss_state == 2;
}
