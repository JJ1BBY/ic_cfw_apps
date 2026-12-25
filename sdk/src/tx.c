/* SPDX-License-Identifier: MIT */
/* Transmitting (permission "tx", SDK 0.2, the owner's common
 * rules for transmitting). One request at a time. The SDK checks before
 * keying, keys only through the radio's own paths (a voice-TX memory: [voice_tx] send;
 * the radio's CW keyer: its character queue, as the CI-V "send CW text" handler does),
 * and stops: at the end, at ic_tx_end, at max_ms on the radio's millisecond counter,
 * and when the module is taken out. A stop that does not take within 1 s is repeated
 * and transmitting stays refused until the next module starts. Everything but the
 * request itself runs in ic__tx_tick (ui.tick, the radio's UI task). */
#include <stdint.h>
#include "ic705.h"

void ic_log(const char *s);
void ic_log_u32(const char *s, uint32_t v);
int ic__in_module_thread(void);
int ic__cw_ready(void);
int ic__cw_put(const char *tx_text);
void ic__cw_stop(void);
void ic__vtx_start(uint32_t ch);
void ic__vtx_stop(void);

#if defined(IC_VTX_SEND) && defined(IC_RADIO_TX_STATE) && defined(IC_MS_COUNTER)
#define TX_ON 1
#endif

#ifdef TX_ON
enum { S_IDLE, S_WAIT, S_ON, S_STOPPING };

static volatile uint32_t tx_st;                /* S_* */
static volatile int32_t tx_cur;                /* the handle of the request in tx_st */
static int32_t tx_last, tx_last_end;              /* the last finished request and how it ended */
static uint32_t tx_next = 1u;
static struct ic_tx_req tx_rq;
static char tx_text[IC_TX_DV_TEXT_MAX + 2];          /* CW, or a DV line and its LF */
static uint32_t tx_fed, tx_t_req, tx_t_clear, tx_t_key, tx_t_stop, tx_seen_on, tx_end_why, tx_again;
static volatile uint32_t tx_end_asked, tx_busy_mark, tx_locked;
volatile uint32_t ic__tx_count, ic__tx_timeouts, ic__tx_watchdogs, ic__tx_cw_parts;   /* read by the tests */

static uint32_t now_ms(void)
{
    return *(const volatile uint32_t *)IC_MS_COUNTER;
}

/* The two places the radio is asked (kept as functions of their own, never inlined, so that an
 * emulator test can stand in for them with a code hook at their entry: the user's PTT, a stop that
 * does not take; nothing in the module or the resident part switches them):
 *   ic__tx_on_air: 1 while the radio transmits (its transmit state, its voice TX, its keyer)
 *   ic__tx_stop_radio: stop the radio's voice TX or keyer for the current request */
__attribute__((noinline)) int ic__tx_on_air(void)
{
    return *(const volatile uint8_t *)IC_RADIO_TX_STATE != 0 || ic_voice_tx_busy() || ic_cw_busy() == 1;
}
#define radio_on_air ic__tx_on_air

/* 1 = the radio is in a state in which the SDK does not transmit */
static int refused(void)
{
#ifdef IC_TX_REFUSE
    /* states of the radio in which the SDK does not transmit (the profile's [[tx_refuse]]: byte address,
     * mask, value), whatever the radio itself would allow */
    static const uint32_t refuse[][3] = { IC_TX_REFUSE };
    for (uint32_t i = 0; i < sizeof refuse / sizeof refuse[0]; i++)
        if ((*(const volatile uint8_t *)refuse[i][0] & refuse[i][1]) == refuse[i][2])
            return 1;
#endif
    return 0;
}

/* that, or the radio's own "may transmit now" judgement (W1): 1 = it may not */
static int inhibited(void)
{
    if (refused())
        return 1;
#ifdef IC_TX_CHECK
    return ((uint32_t (*)(void))IC_TX_CHECK)() != 0u;   /* ARM code, read only */
#else
    return 0;
#endif
}

static int in_task(void)
{
    uint32_t cpsr;
    __asm__ volatile ("mrs %0, cpsr" : "=r"(cpsr));
    uint32_t mode = cpsr & 0x1Fu;
    if (mode == 0x12u || mode == 0x11u)                   /* IRQ, FIQ */
        return 0;
    return !ic__in_module_thread();
}

static void finish(int32_t why)
{
    tx_last = tx_cur;
    tx_last_end = why;
    tx_st = S_IDLE;
    tx_cur = 0;
    tx_end_asked = 0;
    if (why < 0)
        ic_log_u32("sdk.tx_end", (uint32_t)why);
}

__attribute__((noinline)) void ic__tx_stop_radio(void)
{
    if (tx_rq.kind == IC_TX_VOICE)
        ic__vtx_stop();
#ifdef IC_DV_CLEAR
    else if (tx_rq.kind == IC_TX_DV)
        ((void (*)(void))IC_DV_CLEAR)();          /* the queue empty: the radio ends by itself */
#endif
    else
        ic__cw_stop();
}

static void begin_stop(int32_t why)
{
    ic__tx_stop_radio();
    tx_end_why = (uint32_t)why;
    tx_t_stop = now_ms();
    tx_again = 0;
    tx_st = S_STOPPING;
}
#endif

#ifdef IC_DV_PUT
/* D-STAR slow data: the firmware's own DV data queue, as data from USB(B) */
typedef void (*dv_put_t)(const char *, uint32_t);
#define DV_U8(a) (*(const volatile uint8_t *)(a))
#define DV_U16(a) (*(const volatile uint16_t *)(a))

static int dv_queue_empty(void)
{
    return DV_U16(IC_DV_QUEUE + 4u) == DV_U16(IC_DV_QUEUE + 6u);
}

/* 1 = the radio is set up for it: DV mode, "DV data TX" Auto, fast data OFF, a MY call sign, the
 * queue and USB(B)'s ring empty, the queue not held by another user (GPS ...) */
static int dv_ready(void)
{
    uint32_t i, sp = 1;
    if (DV_U8(IC_DV_MODE_AT) != IC_DV_MODE_DV || DV_U8(IC_DV_AUTO) != 1u || DV_U8(IC_DV_FAST) != 0u)
        return 0;
    for (i = 0; i < 8u; i++)
        if (DV_U8(IC_DV_MY + i) != ' ' && DV_U8(IC_DV_MY + i) != 0)
            sp = 0;
    if (sp || !dv_queue_empty() || DV_U8(IC_DV_OWNER) > 1u)
        return 0;
    return DV_U8(IC_DV_USBB_RING + 4u) == DV_U8(IC_DV_USBB_READ);
}

/* queue the line and a LF, twice; 0 = no room (nothing queued) */
static int dv_queue(const char *t, uint32_t n)
{
    if (((uint32_t (*)(void))IC_DV_FREE)() < 2u * (n + 1u) + 1u)
        return 0;
    if (DV_U8(IC_DV_OWNER) <= 1u)
        ((void (*)(uint32_t))IC_DV_OWNER_TAKE)(1u);
    for (int k = 0; k < 2; k++) {
        ((dv_put_t)IC_DV_PUT)(t, n);
        ((dv_put_t)IC_DV_PUT)("\n", 1u);
    }
    return 1;
}
#endif

int ic_tx_request(const struct ic_tx_req *r)
{
#ifdef TX_ON
    uint32_t limit;
    if (!in_task())
        return IC_TX_E_CONTEXT;
    if (!r || (r->kind != IC_TX_VOICE && r->kind != IC_TX_CW && r->kind != IC_TX_DV))
        return IC_TX_E_ARG;
#ifndef IC_DV_PUT
    if (r->kind == IC_TX_DV)
        return IC_TX_E_ARG;
#endif
    limit = r->kind == IC_TX_VOICE ? IC_TX_VOICE_MAX_MS : r->kind == IC_TX_CW ? IC_TX_CW_MAX_MS : IC_TX_DV_MAX_MS;
    if (r->max_ms == 0 || r->max_ms > limit)
        return IC_TX_E_ARG;
    if (r->kind == IC_TX_VOICE && r->channel > 7u)
        return IC_TX_E_ARG;
    if (r->kind == IC_TX_CW || r->kind == IC_TX_DV) {
        uint32_t n = 0, max = r->kind == IC_TX_CW ? IC_TX_TEXT_MAX : IC_TX_DV_TEXT_MAX;
        if (!r->text)
            return IC_TX_E_ARG;
        while (r->text[n] && n <= max)
            n++;
        if (n == 0 || n > max)
            return IC_TX_E_ARG;
    }
    if (tx_locked)
        return IC_TX_E_LOCKED;
    if (tx_st != S_IDLE || radio_on_air())
        return IC_TX_E_OTHER;
    if (r->kind == IC_TX_VOICE && ic_voice_tx_memory(r->channel) != 0)
        return IC_TX_E_EMPTY;
    if (r->kind == IC_TX_CW && !ic__cw_ready())
        return IC_TX_E_MODE;
#ifdef IC_DV_PUT
    if (r->kind == IC_TX_DV && !dv_ready())
        return IC_TX_E_MODE;
#endif
    if (inhibited())
        return IC_TX_E_INHIBIT;
    tx_rq = *r;
    if (!tx_rq.give_up_ms)
        tx_rq.give_up_ms = 10000u;
    if (tx_rq.kind == IC_TX_CW || tx_rq.kind == IC_TX_DV) {
        uint32_t i = 0;
        for (; r->text[i]; i++)
            tx_text[i] = r->text[i];
        tx_text[i] = 0;
        tx_rq.text = tx_text;
    }
    tx_fed = 0;
    tx_seen_on = 0;
    tx_end_asked = 0;
    tx_t_req = tx_t_clear = now_ms();
    tx_cur = (int32_t)tx_next;
    tx_next = tx_next >= 0x7FFFFFFFu ? 1u : tx_next + 1u;
    tx_st = S_WAIT;
    return tx_cur;
#else
    (void)r;
    return IC_TX_E_RADIO;
#endif
}

int ic_tx_state_of(int handle)
{
#ifdef TX_ON
    if (handle <= 0)
        return 0;
    if (handle == tx_cur)
        return tx_st == S_WAIT ? IC_TX_WAITING : IC_TX_ON;   /* S_STOPPING: still on the air */
    if (handle == tx_last)
        return tx_last_end;
    return 0;
#else
    (void)handle;
    return 0;
#endif
}

void ic_tx_end(int handle)
{
#ifdef TX_ON
    if (handle > 0 && handle == tx_cur)
        tx_end_asked = 1;
#else
    (void)handle;
#endif
}

void ic_tx_channel_busy(int busy)
{
#ifdef TX_ON
    tx_busy_mark = busy != 0;
#else
    (void)busy;
#endif
}

/* "audio.tx" goes to the modules only while a voice request is on the air */
int ic__tx_audio_on(void)
{
#ifdef TX_ON
    return (tx_st == S_ON || tx_st == S_STOPPING) && tx_rq.kind == IC_TX_VOICE;
#else
    return 0;
#endif
}

#ifdef IC_AUDIO_TX_HALF
/* The radio's transmit samples are 16 kHz, 12 a block: the handlers get 6 at 8 kHz (out: every other one of the
 * radio's) and what they put there is doubled here. Between two samples comes a half-band filter's value (a
 * 3 kHz tone's image at 5 kHz: -44 dB, lower tones less), one block late. A block the handlers left as it was is
 * left as it was: the user's own recording goes out untouched. */
static int16_t up_old[12];                    /* the two blocks before this one */
void ic__tx_up2(int16_t *fw, const int16_t *x)
{
    static const int32_t h[6] = { 20567, -6044, 2790, -1305, 535, -159 };      /* Q15, sum 0.5 */
    int16_t v[18];
    int changed = 0;
    for (int i = 0; i < 12; i++)
        v[i] = up_old[i];
    for (int i = 0; i < 6; i++) {
        v[12 + i] = x[i];
        changed |= x[i] != fw[2 * i];
    }
    for (int i = 0; i < 12; i++)
        up_old[i] = v[6 + i];
    if (!changed)
        return;
    for (int i = 0; i < 6; i++) {
        int32_t s = 1 << 14;
        for (int k = 0; k < 6; k++)
            s += h[k] * (v[6 + i - k] + v[7 + i + k]);
        s >>= 15;
        fw[2 * i] = v[6 + i];
        fw[2 * i + 1] = (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
    }
}
#endif

/* ui.tick, ahead of the modules' handlers */
void ic__tx_tick(void)
{
#ifdef TX_ON
    uint32_t now = now_ms();
    switch (tx_st) {
    case S_WAIT:
        if (tx_end_asked) {
            finish(IC_TX_CANCELLED);                      /* never keyed */
            break;
        }
        if (radio_on_air()) {                          /* the user's PTT (or another sender) wins */
            finish(IC_TX_E_OTHER);
            break;
        }
        if (tx_busy_mark)
            tx_t_clear = now;
        if (now - tx_t_req >= tx_rq.give_up_ms) {
            finish(IC_TX_E_BUSY);
            break;
        }
        if (tx_busy_mark || now - tx_t_clear < tx_rq.clear_ms)
            break;
        if (inhibited()) {
            finish(IC_TX_E_INHIBIT);
            break;
        }
        if (tx_rq.kind == IC_TX_VOICE) {
            if (ic_voice_tx_memory(tx_rq.channel) != 0) {
                finish(IC_TX_E_EMPTY);
                break;
            }
#ifdef IC_AUDIO_TX_HALF
            for (int i = 0; i < 12; i++)
                up_old[i] = 0;
#endif
            ic__vtx_start(tx_rq.channel);
#ifdef IC_DV_PUT
        } else if (tx_rq.kind == IC_TX_DV) {
            uint32_t n = 0;
            while (tx_text[n])
                n++;
            if (!dv_ready() || !dv_queue(tx_text, n)) {
                finish(IC_TX_E_MODE);
                break;
            }
#endif
        } else {
            int n = ic__cw_put(tx_text);
            if (n <= 0) {
                finish(IC_TX_E_MODE);
                break;
            }
            tx_fed = (uint32_t)n;
            ic__tx_cw_parts++;
        }
        tx_t_key = now;
        ic__tx_count++;
        tx_st = S_ON;
        break;
    case S_ON:
        if (radio_on_air())
            tx_seen_on = 1;
        if (tx_rq.kind == IC_TX_CW && tx_text[tx_fed]) {          /* the queue holds 64: the rest as it empties */
            int n = ic__cw_put(tx_text + tx_fed);
            if (n > 0) {
                tx_fed += (uint32_t)n;
                ic__tx_cw_parts++;
            }
        }
        if (tx_end_asked) {
            begin_stop(IC_TX_DONE);
#ifdef IC_TX_REFUSE
        } else if (refused()) {                           /* the user turned dualwatch on, ...: stop at once */
            begin_stop(IC_TX_E_INHIBIT);
#endif
        } else if (now - tx_t_key >= tx_rq.max_ms) {
            ic__tx_timeouts++;
            ic_log_u32("sdk.tx_timeout", tx_rq.max_ms);
            begin_stop(IC_TX_E_TIMEOUT);
        } else if (!tx_seen_on && now - tx_t_key >= (tx_rq.kind == IC_TX_DV ? 3000u : 1500u)) {
            begin_stop(IC_TX_E_RADIO);                    /* the radio never went on the air */
        } else if (tx_seen_on && !(tx_rq.kind == IC_TX_CW && tx_text[tx_fed])
#ifdef IC_DV_PUT
                   && !(tx_rq.kind == IC_TX_DV && !dv_queue_empty())
#endif
                   && !ic_voice_tx_busy() && ic_cw_busy() != 1) {
            tx_st = S_STOPPING;                              /* its own end: wait for the receive state */
            tx_end_why = (uint32_t)IC_TX_DONE;
            tx_t_stop = now;
            tx_again = 0;
        }
        break;
    case S_STOPPING:
        if (!ic__tx_on_air()) {
            finish((int32_t)tx_end_why);
        } else if (now - tx_t_stop >= 1000u) {
            if (!tx_again) {                                 /* stop again, once */
                tx_again = 1;
                tx_t_stop = now;
                ic__tx_stop_radio();
            } else {
                ic__tx_watchdogs++;
                ic_log("sdk.tx_watchdog");
                tx_locked = 1;                               /* until the next module starts */
                finish(IC_TX_E_TIMEOUT);
            }
        }
        break;
    default:
        break;
    }
#endif
}

/* the SD loader takes the module out (runtime.c ic__module_end) */
void ic__tx_module_end(void)
{
#ifdef TX_ON
    if (tx_st == S_ON || tx_st == S_STOPPING) {
        ic__tx_stop_radio();
        finish(IC_TX_E_STOPPED);
    } else if (tx_st == S_WAIT) {
        finish(IC_TX_E_STOPPED);
    }
    tx_busy_mark = 0;
#endif
}

void ic__tx_module_begin(void)
{
#ifdef TX_ON
    tx_locked = 0;
    tx_busy_mark = 0;
#endif
}
