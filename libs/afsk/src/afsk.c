/* SPDX-License-Identifier: MIT */
/* The common AFSK part: a library read into heap_a while a module that
 * asks for it ([depends] libraries = ["afsk"]) is in. Receiving: audio.rx (an interrupt) decimates
 * to 9.6 kHz into a ring; the module's worker calls ic_afsk_recv, which runs the demodulator
 * (aprs_rx.c). Sending: the radio's own voice TX of a memory prepared as silence, its sound replaced
 * through audio.tx (aprs_tx.c), keyed and stopped by the SDK's transmit request; DCD is the request's
 * channel-busy mark while it waits. Nothing here touches the frequency, the mode or any transmit
 * setting. The code is the APRS module's (mods/aprs/src, aprs_send.c's voice-memory handling). */
#include <stdint.h>
#include "ic705.h"
#include "ic705_radio.h"
#include "ic705_afsk.h"
#include "aprs_rx.h"
#include "aprs_tx.h"

/* ---- receiving ---- */
#define RING 8192u                                   /* 0.85 s at 9.6 kHz */
static int16_t *ring;
static struct aprs_rx *rx;
static volatile uint32_t wr, rd, listening;
volatile uint32_t afsk_overruns, afsk_frames;        /* read by the tests */

/* audio.rx (the timer interrupt): 36 samples at 48 kHz -> 7 or 8 at 9.6 kHz */
void lib_rx(const int16_t *s)
{
    if (!listening)
        return;
    int16_t o[8];
    uint32_t n = aprs_decim(rx, s, IC_AUDIO_RX_BLOCK, o), w = wr;
    for (uint32_t i = 0; i < n; i++)
        ring[w++ % RING] = o[i];
    wr = w;
}

int ic_afsk_listen(int on)
{
    if (!on) {
        listening = 0;
        return 1;
    }
    if (!ring) {
        uint8_t *blk = (uint8_t *)ic_alloc(RING * 2u + sizeof(struct aprs_rx));
        if (!blk)
            return 0;
        rx = (struct aprs_rx *)(blk + RING * 2u);
        aprs_rx_init(rx);
        ring = (int16_t *)blk;
        rd = wr = 0;
    }
    listening = 1;
    return 1;
}

int ic_afsk_recv(uint8_t *frame, uint32_t max)
{
    if (!ring || !frame)
        return 0;
    uint32_t end = wr;
    if (end - rd > RING) {                           /* the worker fell a ring behind */
        rd = end - RING;
        afsk_overruns++;
    }
    while (rd != end) {
        int32_t x = ring[rd % RING];
        rd++;
        if (aprs_rx_sample(rx, x)) {
            uint32_t n = rx->f.len, k = n < max ? n : max;
            for (uint32_t i = 0; i < k; i++)
                frame[i] = rx->f.b[i];
            afsk_frames++;
            return (int)k;
        }
    }
    return 0;
}

int ic_afsk_busy(void)
{
    return ring && listening && aprs_rx_busy(rx);
}

/* ---- the voice memory (worker) ---- */
#define NO_FILE (-5)
#define BUF 2048u
static char vpath[] = "C:\\IC-705\\VoiceTx\\voicetx0.wav";
static char bak[] = "C:\\IC-705\\AFSKT0.BAK";
static char inf[] = "C:\\IC-705\\AFSKT0.INF";        /* "B": BAK holds the user's recording, "N": it was empty */
static uint8_t *buf;
static uint32_t ch_prepared = 0xFFu;

static void names(uint32_t ch)
{
    vpath[sizeof vpath - 6] = (char)('1' + ch);
    bak[sizeof bak - 6] = (char)('1' + ch);
    inf[sizeof inf - 6] = (char)('1' + ch);
}

static int32_t wav_data(const char *p)
{
    uint8_t h[44];
    int f = ic_file_open(p, 0);
    if (f < 0)
        return f == NO_FILE ? -1 : -2;
    int n = ic_file_read(f, h, sizeof h);
    ic_file_close(f);
    if (n != (int)sizeof h)
        return 0;
    return (int32_t)((uint32_t)h[40] | (uint32_t)h[41] << 8 | (uint32_t)h[42] << 16 | (uint32_t)h[43] << 24);
}

static int copy_file(const char *src, const char *dst)
{
    ic_file_delete(dst);
    int in = ic_file_open(src, 0);
    if (in < 0)
        return 0;
    int out = ic_file_open(dst, 1);
    if (out < 0) {
        ic_file_close(in);
        return 0;
    }
    int ok = 1, n;
    while (ok && (n = ic_file_read(in, buf, BUF)) > 0)
        ok = ic_file_write(out, buf, (uint32_t)n) == n;
    ic_file_close(in);
    return ic_file_close(out) == 0 && ok && n == 0;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static int write_silence(const char *p, uint32_t ms)
{
    static const uint8_t head[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
                                     16, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                     2, 0, 16, 0, 'd', 'a', 't', 'a', 0, 0, 0, 0};
    const uint32_t rate = ic_voice_tx_wav_rate();    /* the one the radio takes (IC-9700: 16 kHz); the sound itself */
    const uint32_t bytes = rate / 1000u * ms * 2u;   /* goes through audio.tx, 8 kHz on every radio. 16 bits */
    if (!rate)
        return 0;
    uint8_t h[44];
    for (uint32_t i = 0; i < 44u; i++)
        h[i] = head[i];
    put32(h + 4, 36u + bytes);
    put32(h + 24, rate);
    put32(h + 28, rate * 2u);
    put32(h + 40, bytes);
    int f = ic_file_open(p, 1);
    if (f < 0)
        return 0;
    int ok = ic_file_write(f, h, sizeof h) == (int)sizeof h;
    for (uint32_t i = 0; i < BUF; i++)
        buf[i] = 0;
    for (uint32_t left = bytes; ok && left;) {
        uint32_t n = left < BUF ? left : BUF;
        ok = ic_file_write(f, buf, n) == (int)n;
        left -= n;
    }
    return ic_file_close(f) == 0 && ok;
}

/* until the memory is want, or also: a second answer that will do (the user's file may be one the radio
 * does not take, 2: put back as it was all the same) */
static void rescan(uint32_t ch, int want, int also)
{
    for (int i = 0; i < 100 && !ic_voice_tx_rescan(); i++)
        ic_sleep_ms(50);
    for (int i = 0; i < 100; i++) {
        const int m = ic_voice_tx_memory(ch);
        if (m == want || m == also)
            return;
        ic_sleep_ms(50);
    }
}

static void restore_ch(uint32_t ch)
{
    char m = 0;
    names(ch);
    int f = ic_file_open(inf, 0);
    if (f < 0)
        return;                                      /* no marker: nothing of ours in the memory */
    int n = ic_file_read(f, &m, 1);
    ic_file_close(f);
    if (n == 1 && (m == 'B' || m == 'N')) {
        ic_file_delete(vpath);
        int ok = m == 'B' ? copy_file(bak, vpath) : 1;
        ic_log_u32("afsk.voice_restored", (uint32_t)ok);
        if (!ok)
            return;                                  /* keep the copy and the marker */
        if (m == 'B')
            ic_file_delete(bak);
        rescan(ch, m == 'B' ? 0 : 1, m == 'B' ? 2 : 1);
    }
    ic_file_delete(inf);
}

int ic_afsk_prepare(uint32_t channel, uint32_t seconds)
{
    if (channel > 7u || seconds < 1u || seconds > 10u)
        return 0;
    if (!buf && !(buf = (uint8_t *)ic_alloc(BUF)))
        return 0;
    restore_ch(channel);                             /* left by a session cut off (a power cut) */
    names(channel);
    const int32_t d = wav_data(vpath);
    if (d < -1) {
        ic_log("afsk.voice_open_failed");            /* the user's file may be there: leave it */
        return 0;
    }
    const char m = d >= 0 ? 'B' : 'N';
    if (d >= 0 && !copy_file(vpath, bak)) {
        ic_log("afsk.voice_backup_failed");
        return 0;
    }
    ic_file_delete(inf);
    int f = ic_file_open(inf, 1);
    if (f < 0)
        return 0;
    int ok = ic_file_write(f, &m, 1) == 1;
    if (ic_file_close(f) != 0 || !ok)
        return 0;
    ic_file_delete(vpath);
    if (d >= 0)
        rescan(channel, 1, 1);                       /* seen empty first: else the 0 of the user's file is taken for ours,
                                                      * and a request in the middle of the reading finds no file */
    if (!write_silence(vpath, seconds * 1000u)) {
        ic_log("afsk.voice_write_failed");
        return 0;
    }
    rescan(channel, 0, 0);
    ch_prepared = channel;
    return ic_voice_tx_memory(channel) == 0;
}

void ic_afsk_restore(void)
{
    if (ch_prepared > 7u || (!buf && !(buf = (uint8_t *)ic_alloc(BUF))))
        return;
    restore_ch(ch_prepared);
    ch_prepared = 0xFFu;
}

/* ---- sending ---- */
static struct aprs_mod mods[2];
static uint32_t nmods, cur;
static volatile int tx_h;
static volatile uint32_t tx_on, sound_done, tail;
#define TAIL_CALLS 200u                              /* 150 ms of 6 samples at 8 kHz after the sound */
volatile uint32_t afsk_sent;                         /* transmissions keyed (tests) */

int ic_afsk_send(const struct ic_afsk_send *s)
{
    if (!s || s->channel > 7u || !s->frame[0] || s->n[0] == 0 || s->n[0] > IC_AFSK_TX_MAX
        || (s->n[1] && (!s->frame[1] || s->n[1] > IC_AFSK_TX_MAX)) || s->level > 100u
        || s->space_db10 < -60 || s->space_db10 > 60 || s->max_ms > IC_TX_VOICE_MAX_MS)
        return IC_TX_E_ARG;
    if (tx_on && (ic_tx_state_of(tx_h) == IC_TX_WAITING || ic_tx_state_of(tx_h) == IC_TX_ON))
        return IC_TX_E_OTHER;
    int32_t amp = (int32_t)(s->level ? s->level : 40u) * 327;
    aprs_mod_start(&mods[0], s->frame[0], s->n[0], s->pre_ms ? s->pre_ms : 300u, amp, s->space_db10);
    nmods = 1;
    uint32_t len = aprs_mod_length(&mods[0]);
    if (s->n[1]) {
        aprs_mod_start(&mods[1], s->frame[1], s->n[1], 10u, amp, s->space_db10);
        len += aprs_mod_length(&mods[1]);
        nmods = 2;
    }
    uint32_t max = s->max_ms ? s->max_ms : len / 8u * 6u / 5u + 1000u;    /* 8 samples a ms, +20 %, +1 s */
    if (max > IC_TX_VOICE_MAX_MS)
        max = IC_TX_VOICE_MAX_MS;
    cur = 0;
    sound_done = tail = 0;
    ic_tx_channel_busy(ic_afsk_busy());
    struct ic_tx_req r = { IC_TX_VOICE, (uint8_t)s->channel, s->clear_ms, max, s->give_up_ms, 0 };
    int h = ic_tx_request(&r);
    if (h > 0) {
        tx_h = h;
        tx_on = 1;
        afsk_sent++;
    }
    return h;
}

/* audio.tx (called by the SDK only while a voice request is on the air) */
void lib_tx(int16_t *s)
{
    if (!tx_on || ic_tx_state_of(tx_h) != IC_TX_ON)
        return;                                      /* not ours */
    for (uint32_t i = 0; i < IC_AUDIO_TX_BLOCK; i++) {
        int16_t v = 0;
        while (cur < nmods) {
            if (aprs_mod_samples(&mods[cur], &v, 1))
                break;
            v = 0;
            if (mods[cur].part >= 3u) {
                cur++;                               /* this frame done: the next one, */
                if (cur < nmods) {                   /* going on from its tone, phase and bit clock */
                    mods[cur].tone = mods[cur - 1].tone;      /* (a fresh NRZI start could make 7 ones: an abort) */
                    mods[cur].phase = mods[cur - 1].phase;
                    mods[cur].clk = mods[cur - 1].clk;
                }
            }
            else
                break;
        }
        s[i] = v;
    }
    if (cur >= nmods)
        sound_done = 1;
    if (sound_done && tail < TAIL_CALLS)
        tail++;
}

/* ui.tick: DCD as the channel-busy mark while waiting; the end after the sound */
void lib_tick(void)
{
    if (!tx_on)
        return;
    int st = ic_tx_state_of(tx_h);
    if (st == IC_TX_WAITING) {
        ic_tx_channel_busy(ic_afsk_busy());
    } else if (st == IC_TX_ON) {
        if (sound_done && tail >= TAIL_CALLS)
            ic_tx_end(tx_h);
    } else {
        tx_on = 0;
        ic_tx_channel_busy(0);
    }
}

/* the loader, before the library is taken out with its module */
void lib_stop(void)
{
    listening = 0;
    if (tx_on)
        ic_tx_end(tx_h);
    tx_on = 0;
    ring = 0;                                        /* the module's heap is given back */
    rx = 0;
    buf = 0;
}
