/* SPDX-License-Identifier: MIT */
/* APRS TX, the module side. Nothing here touches the transmit frequency:
 * the radio's own voice TX of memory T7 keys the transmitter with all its usual checks, and
 * audio.tx replaces its sound with the beacon (aprs_tx.c).
 *
 * Safety:
 *  - sending is off at every start (aprs_tx_on is not a setting) and only the owner turns it on;
 *  - only on the first APRS frequency (looked at until the radio keys), and set to FM (FIL1)
 *    just before (the owner's plan B);
 *  - not with an empty or placeholder call sign, not without a position;
 *  - not while a packet is on the channel: wait until it is clear, give up after 10 s;
 *  - at most one beacon a minute and 30 an hour;
 *  - three limits on the length: the voice memory T7 is a file of 3 s of silence made here,
 *    so the radio itself ends the transmission after 3 s whatever happens to this module;
 *    the module stops the voice TX when the beacon's sound has ended; and if the radio has
 *    not gone back to receive 4 s after the start, it is stopped again and sending is locked
 *    until the module starts again.
 *  - the owner's recording in T7 is copied aside (C:\IC-705\APRSVTX.BAK) and put back when
 *    sending is turned off or the module stops (or at the next start, after a power cut:
 *    the marker C:\IC-705\APRSVTX.INF), as the FT8 module does with T8. */
#include <stdint.h>
#include "ic705.h"
#include "aprs_tx.h"
#include "aprs_send.h"
#include "ic705_afsk.h"                  /* the common AFSK part (AFSK.ICL): the sound, T7, the request */
#ifdef IC_CFG_MSG
#include "aprs_msgio.h"
/* APRS MSG: messages and acknowledgements go the same way as a beacon (this one engine:
 * check(), the clear channel, FM, the voice TX, its stop and watchdog); only the information
 * field differs. 10 s after any transmission (the owner, 2026-12-17), not the beacon's minute;
 * the same 30 an hour; no position needed. The rules (aprs_msg.c) keep the same message and
 * the same acknowledgement 30 s apart. */
#define MSG_GAP (10u * 9600u)
static char msg_info[MSG_INFO + 1u];
static uint32_t msg_n, msg_tok, from_msg;
#endif

#define CH 7u                                /* voice memory T7 (the owner, 2026-12-15) */
#define MS(x) ((uint32_t)(x) * 96u / 10u)    /* ms -> 9.6 kHz samples */
#define CLEAR_MS 500u                        /* the channel clear this long before keying (the SDK waits) */
#define GIVE_UP_MS 10000u                    /* not keyed within this: given up (the SDK) */
#define MODE_WAIT MS(200)
#define MIN_GAP (60u * 9600u)
#define HOUR (3600u * 9600u)
#define HOUR_MAX 30u
#define FILE_S 3u                            /* T7 as 3 s of silence (the radio's own end of it) */

volatile uint32_t aprs_tx_on;                /* the owner turned sending on (never from the settings) */
volatile uint32_t aprs_tx_req;               /* 1: send a beacon now (a button; the tests) */
volatile uint32_t aprs_tx_step, aprs_tx_why, aprs_tx_sent, aprs_tx_ready, aprs_tx_locked;
volatile uint32_t aprs_tx_key_ms;            /* the last: from the start to receiving again */

static uint32_t t_step, t_key;
static int tx_h;                             /* the SDK's request (ic_tx_request), 0 = none */
static uint32_t sent_at[HOUR_MAX], sent_n;

#ifdef IC_CFG_BEACON
#include "aprs_auto.h"
#include "aprs_smart.h"
volatile uint32_t aprs_auto_on, aprs_auto_wait, aprs_auto_left_s, aprs_auto_sent, aprs_auto_min = 10;
volatile uint32_t aprs_smart_on, aprs_smart_ok, aprs_smart_kmh10, aprs_smart_course, aprs_smart_rate_s,
    aprs_smart_turns;
static struct aprs_auto au;
static uint32_t auto_try, from_auto;         /* this request / this beacon came from the timer */
static struct aprs_motion mo;
static struct aprs_smart_cfg sc;
static uint32_t course_at = 360u, rx_at, rx_seen;
#define RX_STALE (3u * 9600u)                /* no RMC for 3 s: the speed and course not known */
#endif

static char call[10], path[40], comment[44], sym[3];
static uint32_t amb, delay_ms = 300, level = 40;
static int32_t space_db10;
static uint8_t frame[APRS_TX_MAX];

static void copy(char *d, const char *s, uint32_t max)
{
    uint32_t i = 0;
    while (s && s[i] && i + 1u < max) {
        d[i] = s[i];
        i++;
    }
    d[i] = 0;
}

static int32_t clamp(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* ---- the voice memory T7 (worker): the common AFSK part keeps the owner's recording aside
 * (C:\IC-705\AFSKT7.BAK) and puts it back (ic_afsk_prepare / ic_afsk_restore) ---- */
static uint32_t files_on;

void send_init(void)
{
    copy(call, ic_setting_str("mycall"), sizeof call);
    for (uint32_t i = 0; call[i]; i++)
        if (call[i] >= 'a' && call[i] <= 'z')
            call[i] = (char)(call[i] - 32);
    {                                        /* "WIDE1-1 WIDE2-1" -> "WIDE1-1,WIDE2-1" */
        const char *p = ic_setting_str("tx_path");
        uint32_t n = 0;
        for (uint32_t i = 0; p && p[i] && n + 1u < sizeof path; i++) {
            if (p[i] != ' ')
                path[n++] = p[i];
            else if (n && path[n - 1u] != ',')
                path[n++] = ',';
        }
        if (n && path[n - 1u] == ',')
            n--;
        path[n] = 0;
    }
    copy(comment, ic_setting_str("tx_comment"), sizeof comment);
    {
        static const char codes[] = "> - [ b < k ; j";   /* the choices of tx_symbol, in order */
        const uint32_t k = (uint32_t)clamp(ic_setting_int("tx_symbol"), 0, 7);
        sym[0] = '/';
        sym[1] = codes[2u * k];
    }
    amb = (uint32_t)clamp(ic_setting_int("tx_ambiguity"), 0, 4);
    delay_ms = (uint32_t)clamp(ic_setting_int("tx_delay"), 100, 1000);
    level = (uint32_t)clamp(ic_setting_int("tx_level"), 1, 100);
    space_db10 = clamp(ic_setting_int("tx_space"), -60, 60);
#ifdef IC_CFG_BEACON
    {
        static const uint8_t min[] = {3, 5, 10, 20, 30, 60};   /* the choices of beacon, in order */
        aprs_auto_min = min[clamp(ic_setting_int("beacon"), 0, 5)];
        aprs_smart_on = ic_setting_int("beacon_mode") == 1;
        sc.slow_kmh = (uint32_t)clamp(ic_setting_int("sb_slow"), 2, 30);
        sc.fast_kmh = (uint32_t)clamp(ic_setting_int("sb_fast"), 2, 90);
        if (sc.fast_kmh <= sc.slow_kmh)
            sc.fast_kmh = sc.slow_kmh + 1u;
        sc.slow_s = (uint32_t)clamp(ic_setting_int("sb_slow_rate"), 1, 100) * 60u;
        sc.fast_s = (uint32_t)clamp(ic_setting_int("sb_fast_rate"), 60, 180);
        sc.angle = (uint32_t)clamp(ic_setting_int("sb_angle"), 5, 90);
        sc.slope = (uint32_t)clamp(ic_setting_int("sb_slope"), 10, 2550);
        sc.turn_s = (uint32_t)clamp(ic_setting_int("sb_turn_time"), 5, 180);
    }
#endif
    /* a recording left aside by a session cut off (a power cut): the AFSK part puts it back at
     * its next prepare (its own AFSKT7.BAK; the old APRSVTX.BAK of APRS before 1.40B.04 is not
     * read any more) */
}

#ifdef IC_CFG_BEACON
volatile uint32_t aprs_set_state, aprs_set_save;    /* the settings page: saved? (ui.h); save now */

void send_settings(void)
{
    static const char codes[] = "> - [ b < k ; j";
    sym[1] = codes[2u * (uint32_t)clamp(ic_setting_int("tx_symbol"), 0, 7)];
    amb = (uint32_t)clamp(ic_setting_int("tx_ambiguity"), 0, 4);
    static const uint8_t min[] = {3, 5, 10, 20, 30, 60};
    aprs_auto_min = min[clamp(ic_setting_int("beacon"), 0, 5)];
    aprs_smart_on = ic_setting_int("beacon_mode") == 1;
    sc.slow_kmh = (uint32_t)clamp(ic_setting_int("sb_slow"), 2, 30);
    if (sc.fast_kmh <= sc.slow_kmh)
        sc.fast_kmh = sc.slow_kmh + 1u;
}
#endif

void send_view(struct send_view *v)
{
    v->call = call;
    v->path = path;
    v->comment = comment;
    v->sym[0] = sym[0];
    v->sym[1] = sym[1];
    v->amb = amb;
}

void send_files(void)
{
    if (aprs_tx_on && !files_on) {
        files_on = 1;
        aprs_tx_ready = (uint32_t)ic_afsk_prepare(CH - 1u, FILE_S);
        ic_log_u32("aprs.tx_ready", aprs_tx_ready);
    } else if (!aprs_tx_on && files_on && aprs_tx_step == STEP_IDLE) {
        files_on = 0;
        aprs_tx_ready = 0;
        ic_afsk_restore();
        ic_log("aprs.tx_voice_back");
    }
}

void send_files_off(void)
{
    if (files_on) {
        files_on = 0;
        aprs_tx_ready = 0;
        ic_afsk_restore();
        ic_log("aprs.tx_voice_back");
    }
}

/* ---- the steps (ui.tick) ---- */
static void refuse(uint32_t why)
{
    aprs_tx_why = why;
    ic_log_u32("aprs.tx_not_sent", why);
}

/* the SDK's IC_TX_E_INHIBIT in our words: two bands shown (IC-9700: the SDK sends nothing then), or the
 * radio's own judgement */
static uint32_t inhibited(void)
{
    return ic_ui_two_bands() ? WHY_TWO_BANDS : WHY_INHIBIT;
}

static uint32_t sent_last_hour(uint32_t now)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < HOUR_MAX && i < sent_n; i++)
        n += now - sent_at[i] < HOUR;
    return n;
}

/* what may stop a beacon before it starts (0 = none) */
static uint32_t check(const struct send_in *in)
{
    if (aprs_tx_locked)
        return WHY_LOCKED;
    if (!aprs_tx_on)
        return WHY_OFF;
    if (!aprs_tx_ready)
        return WHY_NOT_READY;
    if (!aprs_tx_call_ok(call))
        return WHY_CALL;
    if (ic_ui_two_bands())
        return WHY_TWO_BANDS;                /* the SDK would refuse; a beacon that is due waits for it */
    if (!in->freq_ok)
        return WHY_FREQ;
#ifdef IC_CFG_MSG
    if (!from_msg && !in->own_ok)
        return WHY_POS;
    if (sent_n && in->now - sent_at[(sent_n - 1u) % HOUR_MAX] < (from_msg ? MSG_GAP : MIN_GAP))
        return WHY_TOO_SOON;
#else
    if (!in->own_ok)
        return WHY_POS;
    if (sent_n && in->now - sent_at[(sent_n - 1u) % HOUR_MAX] < MIN_GAP)
        return WHY_TOO_SOON;
#endif
    if (sent_last_hour(in->now) >= HOUR_MAX)
        return WHY_HOUR;
    return 0;
}

void send_stop(void)
{
    if (tx_h)
        ic_tx_end(tx_h);                     /* the SDK stops it (or drops it while it waits) */
    tx_h = 0;
    if (aprs_tx_step != STEP_IDLE)
        ic_log("aprs.tx_stopped");
    aprs_tx_step = STEP_IDLE;
}

static void key(const struct send_in *in)
{
    const struct aprs_tx_station st = {call, path, sym[0], sym[1], amb, comment};
#ifdef IC_CFG_MSG
    char pos[80];
    const char *info = msg_info;
    uint32_t n = msg_n;
    if (!from_msg) {
        n = aprs_tx_position_text(in->lat, in->lon, &st, pos, sizeof pos);
        info = pos;
    }
#else
    char info[80];
    const uint32_t n = aprs_tx_position_text(in->lat, in->lon, &st, info, sizeof info);
#endif
    const uint32_t fn = aprs_tx_frame(&st, info, n, frame, sizeof frame);
    if (!fn) {
        refuse(WHY_FRAME);
        aprs_tx_step = STEP_IDLE;
        return;
    }
    /* through the common AFSK part (AFSK.ICL) and the SDK's one transmit path: it keys voice memory
     * T7 when the channel has been clear for CLEAR_MS (the demodulator's DCD and the radio), gives
     * up after GIVE_UP_MS, plays the frame as AFSK in place of T7's silence, ends the transmission
     * after the sound, stops at max_ms (the sound's length and a margin), and the SDK's watchdog
     * stops the radio if a stop does not take */
    const struct ic_afsk_send rq = {CH - 1u, {frame, 0}, {fn, 0}, delay_ms, level, space_db10, CLEAR_MS, 0,
                                    GIVE_UP_MS};
    const int h = ic_afsk_send(&rq);
    if (h <= 0) {
        refuse(h == IC_TX_E_LOCKED ? WHY_LOCKED : h == IC_TX_E_EMPTY ? WHY_NOT_READY
               : h == IC_TX_E_INHIBIT ? inhibited() : h == IC_TX_E_OTHER ? WHY_TX : WHY_FRAME);
        if (h == IC_TX_E_LOCKED) {
            aprs_tx_locked = 1;
            aprs_tx_on = 0;
        }
        aprs_tx_step = STEP_IDLE;
        return;
    }
    tx_h = h;
    aprs_tx_step = STEP_WAIT;
    ic_log_u32("aprs.tx_asked", (uint32_t)h);
}

/* the request went on the air: count it (the hour's limit, the gap, the rules, the timer) */
static void on_air(const struct send_in *in)
{
    t_key = in->now;
    sent_at[sent_n % HOUR_MAX] = in->now;
    sent_n++;
    aprs_tx_sent++;
#ifdef IC_CFG_MSG
    if (from_msg)
        msgio_sent(msg_tok);                 /* on the air: the rules count it */
#endif
#ifdef IC_CFG_BEACON
    aprs_auto_keyed(&au, in->now);           /* the next interval from here, whoever asked */
    course_at = 360u;                        /* the course "at the beacon": from the positions after it */
    if (from_auto) {
        aprs_auto_sent++;
        ic_log_u32("aprs.auto_sent", aprs_auto_sent);
    }
#endif
    aprs_tx_step = STEP_KEYED;
    ic_log_u32("aprs.tx_start", aprs_tx_sent);
}

/* the request ended without going on the air, or abnormally: why, in our words */
static void ended(int st)
{
    tx_h = 0;
    aprs_tx_step = STEP_IDLE;
    if (st == IC_TX_E_BUSY)
        refuse(WHY_BUSY);
    else if (st == IC_TX_E_INHIBIT)
        refuse(inhibited());
    else if (st == IC_TX_E_OTHER || st == IC_TX_E_RADIO)
        refuse(WHY_TX);
    else if (st == IC_TX_E_EMPTY)
        refuse(WHY_NOT_READY);
    else if (st < 0)
        ic_log_u32("aprs.tx_ended", (uint32_t)st);
}

void send_tick(const struct send_in *in)
{
    const uint32_t now = in->now;
    const int radio_tx = ic_tx_state() != 0;
    /* No beacon after the owner's PTT any more (the owner, 2026-12-16: a press of the PTT always
     * keys the radio itself for a moment, and the module cannot stop that).
     * The radio transmitting still makes a beacon wait (STEP_WAIT, and the timer). */
    uint32_t ask = 0;
#ifdef IC_CFG_MSG
    if (aprs_tx_step == STEP_IDLE)
        from_msg = 0;                        /* set again below only while a message is being tried */
#endif
    if (aprs_tx_req) {
        aprs_tx_req = 0;
        ask = 1;
    }
#ifdef IC_CFG_BEACON
    /* the timer: only another one who asks. It waits (asks nothing) while anything would stop
     * the beacon, another request is there, the radio transmits or a packet is on the channel;
     * then it asks once, and the request goes the way of every other */
    if (!aprs_tx_on || aprs_tx_locked)
        aprs_auto_on = 0;
    uint32_t iv = aprs_auto_min * 60u * 9600u;
    if (aprs_smart_on) {
        /* A2: the receiver's own speed and course (its RMC); none for 3 s: not known */
        if (in->rx_new) {
            rx_seen = 1;
            rx_at = now;
            mo.ok = in->rx_ok;
            mo.kmh10 = in->rx_ok ? in->rx_kmh10 : 0u;
            mo.course_ok = in->rx_ok && in->rx_course_ok;
            mo.course = in->rx_course;
        } else if (!rx_seen || now - rx_at >= RX_STALE) {
            mo.ok = 0;
            mo.course_ok = 0;
        }
        aprs_smart_ok = mo.ok;
        aprs_smart_kmh10 = mo.ok ? mo.kmh10 : 0u;
        aprs_smart_course = mo.course;
        aprs_smart_rate_s = aprs_smart_rate(&sc, &mo);
        iv = aprs_smart_rate_s * 9600u + 1u;     /* "more than the rate" */
    }
    aprs_auto_set(&au, aprs_auto_on, iv, now);
    if (aprs_smart_on && aprs_auto_on && au.have_last && !au.due
        && aprs_smart_turn(&sc, &mo, &course_at, (now - au.last) / 9600u)) {
        au.due = 1;                              /* a corner: due now (it still waits like any other) */
        aprs_smart_turns++;
        ic_log_u32("aprs.smart_turn", aprs_smart_course);
    }
    aprs_auto_left_s = aprs_auto_left(&au, now) / 9600u;
    if (ask)
        auto_try = 0;
    if (aprs_tx_step == STEP_IDLE) {
        uint32_t w = 0;
        if (!ask && aprs_auto_due(&au, now)) {
            w = check(in);
            if (!w && radio_tx)
                w = WHY_TX;
            if (!w && in->busy)
                w = WHY_BUSY;
            if (!w) {
                ask = 1;
                auto_try = 1;
                ic_log("aprs.auto_due");
            }
        }
        aprs_auto_wait = w;
    }
#endif
    if (!aprs_tx_on && aprs_tx_step != STEP_IDLE) {
        send_stop();                         /* turned off while sending */
        return;
    }
#ifdef IC_CFG_MSG
    /* nothing asked for: a message or an acknowledgement, when everything lets it go now */
    if (aprs_tx_step == STEP_IDLE && !ask) {
        uint32_t tok;
        const uint32_t n = msgio_take(msg_info, &tok);
        if (n) {
            from_msg = 1;
            if (!check(in) && !radio_tx && !in->busy && ic_radio_mode(5, 1) == 0) {
                msg_n = n;
                msg_tok = tok;
                aprs_tx_why = WHY_NONE;
                t_step = now;
                aprs_tx_step = STEP_MODE;    /* then key(): the SDK asked, as for a beacon */
                ic_log_u32("aprs.msg_to_send", tok);
            }
        }
    }
    if (aprs_tx_step == STEP_IDLE && ask)
        from_msg = 0;
#endif
    switch (aprs_tx_step) {
    case STEP_IDLE:
        if (ask) {
            const uint32_t why = check(in);
            if (why) {
                refuse(why);
                break;
            }
            if (ic_radio_mode(5, 1) != 0) {  /* FM, FIL1 (plan B), before asking */
                refuse(WHY_MODE);
                break;
            }
            aprs_tx_why = WHY_NONE;
            t_step = now;
            aprs_tx_step = STEP_MODE;
#ifdef IC_CFG_BEACON
            from_auto = auto_try;
            auto_try = 0;
#endif
        }
        break;
    case STEP_MODE:
        if (now - t_step >= MODE_WAIT) {
            if (radio_tx || !in->freq_ok) {
                aprs_tx_step = STEP_IDLE;
                refuse(radio_tx ? WHY_TX : WHY_FREQ);
                break;
            }
#ifdef IC_CFG_BEACON
            /* the position went in these 0.2 s (found by tests/test_aprs_auto.py) */
            if (!in->own_ok
#ifdef IC_CFG_MSG
                && !from_msg
#endif
            ) {
                aprs_tx_step = STEP_IDLE;
                refuse(WHY_POS);
                break;
            }
#endif
            key(in);                         /* the frame now, and the SDK asked */
        }
        break;
    case STEP_WAIT: {                        /* the SDK waits for a clear channel */
        const int st = ic_tx_state_of(tx_h);
        if (st == IC_TX_ON) {
            on_air(in);
        } else if (st != IC_TX_WAITING) {
            ended(st);
        } else if (!in->freq_ok) {           /* the radio left the APRS frequency (the dial, MAIN and SUB */
            ic_tx_end(tx_h);                 /* exchanged): the waiting request is dropped, never keyed */
            tx_h = 0;
            aprs_tx_step = STEP_IDLE;
            refuse(WHY_FREQ);
        }
        break;
    }
    case STEP_KEYED: {                       /* on the air: the AFSK part ends it after the sound */
        const int st = ic_tx_state_of(tx_h);
        if (st == IC_TX_ON)
            break;
        tx_h = 0;
        aprs_tx_step = STEP_IDLE;
        aprs_tx_key_ms = (now - t_key) * 10u / 96u;
        ic_log_u32("aprs.tx_done_ms", aprs_tx_key_ms);
        if (st == IC_TX_E_TIMEOUT) {
            /* it went on past the sound's length (or a stop did not take): the SDK stopped the
             * radio; sending is locked until the module starts again, as the SDK does */
            aprs_tx_locked = 1;
            aprs_tx_why = WHY_LOCKED;
            aprs_tx_on = 0;
            ic_log("aprs.tx_watchdog");
        } else if (st == IC_TX_E_INHIBIT) {
            refuse(inhibited());             /* dualwatch or satellite put on: the SDK cut it off */
        }
        break;
    }
    default:
        break;
    }
}
