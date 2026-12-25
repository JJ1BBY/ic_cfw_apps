/* FT8 / FT4 receive (F1/F2 of), MIT.
 * audio.rx (interrupt): 48 kHz -> 8 kHz (mean of 6) into a ring.
 * worker thread: one block per symbol (FT8 0.16 s, FT4 0.048 s) -> ft8_lib
 * monitor (waterfall); after a slot (15 s / 7.5 s), find candidates, decode,
 * hand the list to the QSO logic and the display.
 * The mode can be switched at run time (panel [MODE]): the monitor is set up
 * again in the memory of the FT8 set-up (glue.c), which is the larger one. */
#include <stdint.h>
#include <string.h>
#include "ic705.h"
#include "common/monitor.h"
#include "ft8/decode.h"
#include "ft8/message.h"
#include "ft8/encode.h"
#include "ft8/constants.h"
#include "ft8_snr.h"
#include "ft8_hash.h"
#include "ft8_shared.h"

#define RATE 8000
#define RING 8192u                        /* about 1 s at 8 kHz */

/* the ring (16 KB) comes from the module heap (ic_alloc) when the worker
 * starts, so that the module area keeps room for the QSO build (the firmware's
 * heap has only some 8 KB above its reserve once the monitor has its blocks);
 * until then audio.rx drops the samples */
static int16_t *volatile ring;
static volatile uint32_t wr, rd;          /* sample counters */
static volatile uint32_t synced;         /* (defined below: the slot clock) */
static uint32_t started;

/* slot boundaries from the radio's clock (ui.tick): the sample counter at
 * the moment the second became a multiple of 15 */
static volatile uint32_t slot_seq, slot_mark;
static struct ic_clock slot_clock;        /* written by ui.tick at each boundary */
static volatile uint32_t slot_parity;     /* 0: second 0/30 (FT8), 0/15/30/45 (FT4); 1: the others */
static uint32_t run_parity;
static struct ic_clock run_clock;         /* the slot being processed (worker's copy) */
static uint8_t last_sec = 0xFF;

__attribute__((target("general-regs-only")))
void on_audio(const int16_t *s)
{
    int16_t *const r = ring;
    if (!r)
        return;
    uint32_t w = wr;
    for (int i = 0; i < IC_AUDIO_RX_BLOCK; i += 6) {
        int32_t sum = s[i] + s[i + 1] + s[i + 2] + s[i + 3] + s[i + 4] + s[i + 5];
        r[w % RING] = (int16_t)(sum / 6);
        w++;
    }
    wr = w;
}

uint32_t ft8_rx_samples(void)
{
    return wr;
}

/* callsign hash table for messages that refer to hashed callsigns (hash.c) */
static void *calls;                     /* its memory, from the heap (worker start) */

static void save_hash(const char *callsign, uint32_t hash)
{
    ft8_hash_save(callsign, hash);
}

static bool lookup_hash(ftx_callsign_hash_type_t type, uint32_t hash, char *callsign)
{
    int shift = type == FTX_CALLSIGN_HASH_10_BITS ? 12 : type == FTX_CALLSIGN_HASH_12_BITS ? 10 : 0;
    return ft8_hash_find(hash, shift, callsign) != 0;
}

static ftx_callsign_hash_interface_t hash_if = { lookup_hash, save_hash };

void *ft8_hash_if(void)
{
    return &hash_if;
}

/* ---- the last decoded slot (shown by ui.c) ---- */
static struct ft8_slot last, *work;      /* work: from the heap (worker start) */
static uint32_t overlay_ok;
/* `last` is written by the worker only, and the worker also draws it (ft8_ui_draw), so a draw never
 * sees half a list. The touch and key handlers run in other tasks and can come in the middle of the
 * copy: they take a line through ft8_slot_line, which gives a whole line of one slot or nothing
 * (last_seq is odd while `last` is being written, and changes with every write). */
static volatile uint32_t last_seq;

const struct ft8_slot *ft8_last_slot(void)
{
    return &last;
}

int ft8_slot_line(uint32_t i, struct ft8_decode *out, uint32_t *parity)
{
    uint32_t q = last_seq;
    if ((q & 1u) || i >= last.n || i >= FT8_MAX_DECODES)
        return 0;
    *out = last.d[i];
    *parity = last.parity;
    return last_seq == q;
}

static uint32_t cty_ask, cty_added, cty_wait;  /* countries still to be read from the card for `last` */

/* the worker's loop, after the draw: one callsign from the card, once the list's text is all queued
 * (or after a second, when nothing is being shown) */
static void cty_step(void)
{
    if (!cty_ask || !(ft8_ui_idle() || ++cty_wait > 50u))
        return;
    uint32_t r = ft8_cty_fill(work, 1);
    cty_added |= r & 1u;
    if (r & 2u)
        return;                                 /* more callsigns: the next pass */
    cty_ask = 0;
    if (cty_added) {
        last_seq++;
        for (uint32_t i = 0; i < work->n; i++) {    /* the same lines: only the countries (and flags) are new */
            memcpy(last.d[i].country, work->d[i].country, sizeof last.d[i].country);
            last.d[i].flag = work->d[i].flag;
        }
        last_seq++;
        ft8_ui_countries();
    }
}

static monitor_t mon;
/* from the heap at the worker's start, after the monitor */
static float *frame;                       /* one block: FT8 1280 samples, FT4 384 */
static ftx_candidate_t *cand;              /* 100 */
static ftx_message_t *seen;                /* 32 */
static volatile uint32_t mode_ft4, req_ft4;     /* current / requested mode */
static uint32_t slots, decoded_total;

/* ---- diagnostics on the radio (build setting diag): one line per event appended to
 * C:\IC-705\FT8DIAG.TXT. T = seconds since the module started (ui.tick, 1600 a second). ---- */
#if IC_CFG_DIAG
static uint32_t dg_overruns, dg_cand, dg_dec;

static char *dg_num(char *p, uint32_t v)
{
    char t[10];
    int n = 0;
    do {
        t[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    while (n)
        *p++ = t[--n];
    return p;
}

static void diag(const char *tag, const char *const *names, const uint32_t *vals, int n)
{
    char b[200], *p = b;
    uint32_t t = ic_tick_count();
    *p++ = 'T';
    *p++ = '=';
    p = dg_num(p, t / 1600u);
    *p++ = '.';
    p = dg_num(p, t % 1600u / 160u);
    *p++ = ' ';
    while (*tag)
        *p++ = *tag++;
    for (int i = 0; i < n && p < b + 170; i++) {
        *p++ = ' ';
        for (const char *s = names[i]; *s; s++)
            *p++ = *s;
        *p++ = '=';
        p = dg_num(p, vals[i]);
    }
    *p++ = '\r';
    *p++ = '\n';
    static const char path[] = "C:\\IC-705\\FT8DIAG.TXT";
    int h = ic_file_open(path, 2);
    if (h < 0)
        h = ic_file_open(path, 1);
    if (h >= 0) {
        ic_file_write(h, b, (uint32_t)(p - b));
        ic_file_close(h);
    }
}
#define DIAG(tag, ...) do { static const char *const dn_[] = { DIAG_NAMES }; const uint32_t dv_[] = { __VA_ARGS__ }; \
    diag(tag, dn_, dv_, (int)(sizeof dv_ / sizeof dv_[0])); } while (0)
#endif

static void decode_slot(void)
{
    int nseen = 0;
    work->n = 0;
    work->start = run_clock;
    work->parity = run_parity;
    work->ft4 = mode_ft4;
    work->valid = 1;
    int n = ftx_find_candidates(&mon.wf, 100, cand, 10);
    float noise = ft8_noise_power(&mon.wf);
    ic_log_u32("ft8.candidates", (uint32_t)n);
#if IC_CFG_DIAG
    dg_cand = (uint32_t)n;
#endif
    for (int i = 0; i < n; i++) {
        ftx_message_t msg;
        ftx_decode_status_t st;
        if (!ftx_decode_candidate(&mon.wf, &cand[i], 25, &msg, &st))
            continue;
        int dup = 0;
        for (int k = 0; k < nseen; k++)
            if (seen[k].hash == msg.hash && !memcmp(seen[k].payload, msg.payload, sizeof msg.payload))
                dup = 1;
        if (dup || nseen >= 32)
            continue;
        seen[nseen++] = msg;
        char text[FTX_MAX_MESSAGE_LENGTH];
        ftx_message_offsets_t off;
        if (ftx_message_decode(&msg, &hash_if, text, &off) != FTX_MESSAGE_RC_OK)
            strcpy(text, "?");
        float hz = (mon.min_bin + cand[i].freq_offset + (float)cand[i].freq_sub / mon.wf.freq_osr) / mon.symbol_period;
        ic_log_u32("ft8.hz", (uint32_t)(hz + 0.5f));
        ic_log(text);
        if (work->n < FT8_MAX_DECODES) {
            struct ft8_decode *d = &work->d[work->n++];
            d->hz = (uint16_t)(hz + 0.5f);
            uint8_t tones[FT4_NN];                 /* the longer of the two */
            if (mode_ft4)
                ft4_encode(msg.payload, tones);
            else
                ft8_encode(msg.payload, tones);
            d->snr = (int16_t)ft8_snr(&mon.wf, &cand[i], tones, noise);
            strncpy(d->text, text, sizeof d->text - 1);
            d->text[sizeof d->text - 1] = 0;
            d->country[0] = 0;
            d->flag = 0;
        }
        decoded_total++;
    }
    ic_log_u32("ft8.decoded", (uint32_t)nseen);
#if IC_CFG_DIAG
    dg_dec = (uint32_t)nseen;
#endif
    /* by audio frequency: a station that calls again is near the same row in the next slot (the
     * decoder finds them in the order of their sync scores, which changes from slot to slot) */
    for (uint32_t i = 1; i < work->n; i++) {
        struct ft8_decode d = work->d[i];
        uint32_t k = i;
        for (; k && work->d[k - 1].hz > d.hz; k--)
            work->d[k] = work->d[k - 1];
        work->d[k] = d;
    }
    /* the list goes up at once, with the countries that are remembered; those that need the card
     * (ctyfile.c) are read afterwards, one callsign a pass of the worker's loop, and added to the
     * picture: the card holds back neither the list nor the next slot's samples */
    cty_ask = ft8_cty_fill(work, 0) ? 1u : 0u;
    cty_added = cty_wait = 0;
    last_seq++;
    last = *work;                               /* one copy: the display never sees a half list */
    last_seq++;
    ft8_tx_heard(&last);                       /* a station near our audio frequency (tx.c) */
    ft8_qso_slot(&last);                       /* decide what to send next */
    ft8_ui_new_slot();
}

static void synced_reset(void);

static int monitor_ok(void)
{
    return mon.wf.mag && mon.window && mon.last_frame && mon.fft_cfg;
}

/* FT8: 300..2700 Hz, the passband of the 2.4 kHz filter (FIL2 of the FT8
 * preset); the waterfall is then 71 KB and fits next to the FFT work.
 * FT4: two time steps per symbol (with one, signals that start half a symbol
 * off the block grid were not decoded at all, tests/test_ft8_snr.py), and
 * 300..2650 Hz so that the waterfall (71,136 bytes) fits in the FT8 one. */
static void setup_monitor(int ft4)
{
    monitor_config_t cfg = { 300.0f, ft4 ? 2650.0f : 2700.0f, RATE, ft4 ? 2 : IC_CFG_TIME_OSR, 2,
                             ft4 ? FTX_PROTOCOL_FT4 : FTX_PROTOCOL_FT8 };
    monitor_init(&mon, &cfg);
    ft8_alloc_done();
}

int ft8_mode_ft4(void)
{
    return (int)mode_ft4;
}

/* the UI: switch between FT8 and FT4 (done by the worker, between slots) */
void ft8_request_mode(int ft4)
{
    req_ft4 = ft4 ? 1u : 0u;
}

volatile uint32_t ft8_worker_ready;               /* set up: the launcher's entry may act (ui.c) */

static void worker(void *arg)
{
    (void)arg;
    /* the display buffer must come from the uncached heap: take it first */
    overlay_ok = (uint32_t)ft8_ui_open();
    ft8_evlog_start();                         /* the events to FT8EVT.TXT from here on */
    ft8_cfg_load();                            /* the settings file on the SD card */
    ft8_freq_load();                           /* the list of FT8 / FT4 frequencies (freq.c) */
    ft8_ui_preset_boot();                      /* FT8 was running at a power cut: settings back */
    /* always FT8 first: its blocks are the larger ones, and FT4 reuses them */
    ft8_alloc_record(1);
    setup_monitor(0);
    ft8_alloc_record(0);
    if (monitor_ok() && ft8_cfg.mode_ft4) {
        ft8_alloc_reuse();
        setup_monitor(1);
        mode_ft4 = req_ft4 = 1;
    }
    if (!monitor_ok()) {
        ic_log("ft8.no_memory");
        if (overlay_ok) {
            ic_overlay_print(4, 150, "FT8: NOT ENOUGH MEMORY", 2, 1);
            ic_overlay_window(150, 112);
            ic_overlay_show(1);
        }
        for (;;) {
            ft8_evlog_poll(0);
            ic_sleep_ms(1000);
        }
    }
    frame = ic_alloc(1280u * sizeof *frame);
    cand = ic_alloc(100u * sizeof *cand);
    seen = ic_alloc(32u * sizeof *seen);
    work = ic_alloc(sizeof *work);
    calls = ic_alloc(ft8_hash_bytes());
    int16_t *rg = ic_alloc(RING * sizeof *rg);
    ring = rg;
    ft8_hash_init(calls);
    ft8_hash_keep(ft8_cfg.mycall);              /* our own callsign is never pushed out of the table */
    if (!frame || !cand || !seen || !work || !calls || !rg || !ft8_snr_init()) {
        ic_log("ft8.no_memory_buffers");
        for (;;) {
            ft8_evlog_poll(0);
            ic_sleep_ms(1000);
        }
    }
    ic_log_u32("ft8.block", (uint32_t)mon.block_size);
    ic_log_u32("ft8.wf_bytes", (uint32_t)(mon.wf.max_blocks * mon.wf.time_osr * mon.wf.freq_osr * mon.wf.num_bins));
    ic_log_u32("ft8.heap_left", ic_alloc_left());
    ic_log_u32("ft8.fw_heap_free", ic_fw_free());
    ic_log_u32("ft8.overlay", overlay_ok);
    ft8_qso_init();
    ft8_log_load();
    ft8_tx_prepare();
    ft8_tx_set_mode((int)mode_ft4);
    ft8_ui_dirty();
    uint32_t seen_seq = slot_seq, running = 0, was_launched = 0;
    ft8_worker_ready = 1;
#if IC_CFG_DIAG
    uint32_t dg_hb = ic_tick_count(), dg_t0 = 0, dg_busy = 0;
    {
        struct ic_clock c0;
        ic_clock(&c0);
#define DIAG_NAMES "block", "maxblocks", "wfbytes", "heapleft", "fwfree", "overlay", "hour", "min", "sec"
        DIAG("START", (uint32_t)mon.block_size, (uint32_t)mon.wf.max_blocks,
             (uint32_t)(mon.wf.max_blocks * mon.wf.time_osr * mon.wf.freq_osr * mon.wf.num_bins), ic_alloc_left(),
             ic_fw_free(), overlay_ok, c0.hour, c0.min, c0.sec);
#undef DIAG_NAMES
    }
#endif
    for (;;) {
#if IC_CFG_DIAG
        if (ic_tick_count() - dg_hb >= 5u * 1600u) {          /* every 5 s: is anything moving? */
            struct ic_clock c1;
            ic_clock(&c1);
            dg_hb = ic_tick_count();
#define DIAG_NAMES "launched", "running", "blocks", "backlog", "wr", "seq", "synced", "slots", "overruns", "busy_ms", "min", "sec"
            DIAG("HB", (uint32_t)ft8_ui_launched(), running, (uint32_t)mon.wf.num_blocks, wr - rd, wr, slot_seq, synced,
                 slots, dg_overruns, dg_busy * 10u / 16u, c1.min, c1.sec);
#undef DIAG_NAMES
            dg_busy = 0;
        }
        dg_t0 = ic_tick_count();
#endif
        uint32_t now_launched = (uint32_t)ft8_ui_launched();
        if (now_launched != was_launched) {           /* the voice memory: put aside / back (file work) */
            was_launched = now_launched;
            ft8_tx_launch((int)now_launched);
            if (now_launched)
                ft8_borrow_start();
            ft8_ui_preset_marker((int)now_launched);
            ft8_ui_dirty();
        }
        /* taken out of RAM (SD builds): stopped above, the
         * voice memory back, nothing being sent: this thread is done */
        if (ic_module_stopping() && !now_launched && !ft8_tx_active()) {
            ic_log("ft8.worker_done");
            ft8_evlog_poll(1);
            return;
        }
        if (req_ft4 != mode_ft4 && !ft8_tx_active()) {    /* switch the mode */
            ft8_qso_stop();
            ft8_tx_unqueue();
            ft8_alloc_reuse();
            setup_monitor((int)req_ft4);
            mode_ft4 = req_ft4;
            ft8_tx_set_mode((int)mode_ft4);
            last_seq++;
            last.n = 0;
            last.valid = 0;
            last_seq++;
            cty_ask = 0;
            running = 0;
            synced_reset();
            seen_seq = slot_seq;
            ic_log_u32("ft8.mode_ft4", mode_ft4);
            ft8_ui_dirty();
        }
        /* first finish the slot being processed: its last block is complete
         * only just before the next boundary (FT4: 59,904 of 60,000 samples,
         * 12 ms; the loop wakes every 20 ms), so the new slot must not throw
         * it away */
        while (running && wr - rd >= (uint32_t)mon.block_size) {
            if (wr - rd > RING) {                          /* fell behind: skip */
                rd = wr - (uint32_t)mon.block_size;
                ic_log("ft8.overrun");
#if IC_CFG_DIAG
                dg_overruns++;
#endif
            }
            for (int i = 0; i < mon.block_size; i++)
                frame[i] = ring[(rd + (uint32_t)i) % RING] * (1.0f / 32768.0f);
            rd += (uint32_t)mon.block_size;
            monitor_process(&mon, frame);
            if (mon.wf.num_blocks >= mon.wf.max_blocks) {
                slots++;
                ic_log_u32("ft8.slot", slots);
#if IC_CFG_DIAG
                uint32_t dg_d0 = ic_tick_count(), dg_ok = (uint32_t)ft8_borrow_intact();
                dg_cand = dg_dec = 0;
#endif
                if (ft8_borrow_intact())
                    decode_slot();
                else
                    ic_log("ft8.borrow_overwritten");   /* this slot's waterfall is not ours: dropped */
#if IC_CFG_DIAG
#define DIAG_NAMES "n", "borrow_ok", "candidates", "decoded", "decode_ms", "overruns", "backlog"
                DIAG("SLOT", slots, dg_ok, dg_cand, dg_dec, (ic_tick_count() - dg_d0) * 10u / 16u, dg_overruns, wr - rd);
#undef DIAG_NAMES
#endif
                running = 0;                       /* wait for the next boundary */
            }
        }
        if (slot_seq != seen_seq) {                /* a slot starts: from its first sample */
            seen_seq = slot_seq;
            uint32_t mark = slot_mark;
#if IC_CFG_DIAG
#define DIAG_NAMES "seq", "hour", "min", "sec", "parity", "mark", "wr", "launched"
            DIAG("BOUNDARY", slot_seq, slot_clock.hour, slot_clock.min, slot_clock.sec, slot_parity, mark, wr,
                 (uint32_t)ft8_ui_launched());
#undef DIAG_NAMES
#endif
            run_clock = slot_clock;
            run_parity = slot_parity;
            rd = (wr - mark < RING - 2u * (uint32_t)mon.block_size) ? mark : wr;
            monitor_reset(&mon);
            running = 1;
        }
        if (running && !ft8_ui_launched())           /* not started: no decoding */
            running = 0;
        /* our own transmission: nothing to hear in this slot, and decoding it
         * (silence: up to 100 false candidates) would take long enough that
         * the start of the next slot falls out of the ring */
        if (running && ft8_tx_on_air()) {        /* (one that was not sent is heard: near_busy, tx.c) */
            running = 0;
            ic_log("ft8.skip_tx_slot");
        }
        ft8_cfg_poll();
        ft8_qso_poll();
        ft8_ui_draw();
        cty_step();
        if (!ft8_tx_active())                      /* not while sending: the radio reads the voice file then */
            ft8_evlog_poll(0);
#if IC_CFG_DIAG
        dg_busy += ic_tick_count() - dg_t0;        /* the pass without its sleep */
#endif
        ic_sleep_ms(20);
    }
}

/* Slot boundaries: taken from the radio's clock when it is trustworthy (at
 * every second that is a multiple of 15), and otherwise counted from the
 * receive samples (FT8 15 s = 120000 at 8 kHz, FT4 7.5 s = 60000; the clock
 * has whole seconds, so FT4's boundaries at x.5 s come from the count). The
 * clock was seen to fall behind while the radio transmits (emulator),
 * so during and right after a transmission the
 * sample count rules. Times inside the minute are kept in half seconds. */
static volatile uint32_t synced;
static uint32_t next_mark, next_half, last_boundary;

static void synced_reset(void)
{
    synced = 0;                                /* wait for the clock's next boundary */
}

static void boundary(const struct ic_clock *c, uint32_t half, uint32_t mark)
{
    uint32_t step = mode_ft4 ? 15u : 30u;          /* slot length in half seconds */
    slot_mark = mark;
    slot_clock = *c;
    slot_clock.sec = (uint8_t)(half / 2u);
    slot_parity = (half / step) & 1u;
    slot_seq++;
    last_boundary = mark;
    next_mark = mark + step * 4000u;
    next_half = (half + step) % 120u;
    synced = 1;
    ft8_tx_slot(slot_parity, mark);
}

void on_tick(void)
{
    struct ic_clock c;
    ic_clock(&c);
    uint32_t now = wr;
    if (c.sec != last_sec) {
        if (last_sec != 0xFF && c.sec % 15u == 0) {
            /* the clock's boundary: use it unless we are transmitting or one
             * was just made from the sample count */
            if (!synced || (!ft8_tx_active() && now - last_boundary > 3u * 8000u))
                boundary(&c, c.sec * 2u, now);
        }
        last_sec = c.sec;
    }
    if (synced && (int32_t)(now - next_mark) >= 0) {
        /* minute and hour as the clock has them now. (They were taken from the boundary before: once
         * the count's boundaries came just before the clock's, which then were never used, the time
         * shown stayed in the minute of the first boundary.) The boundary of second 0 that comes
         * before the clock's own is in the clock's next minute. */
        struct ic_clock t = c;
        if (next_half < 30u && c.sec >= 45u) {
            if (++t.min >= 60u) {
                t.min = 0;
                if (++t.hour >= 24u)
                    t.hour = 0;
            }
        }
        boundary(&t, next_half, next_mark);
    }
    ft8_tx_tick();
    ft8_ui_tick();
    if (!started) {
        started = 1;
        /* 32 KB: monitor_process (ft8_lib) keeps two FFT-sized arrays on the stack,
         * about 20 KB for FT8; 16 KB overflowed */
        ic_log_u32("ft8.thread", ic_thread_start(worker, 0, 32768));
    }
}
