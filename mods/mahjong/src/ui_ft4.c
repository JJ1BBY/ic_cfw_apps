/* SPDX-License-Identifier: MIT */
/* The FT4 table's radio side in the module: the receive audio
 * (hook audio.rx: 48 kHz -> 8 kHz into a ring), and the worker that feeds the part MJFT4.ICP's
 * receiver a symbol at a time and decodes at each slot's end. Parts have no hooks, so the hook is
 * here; the part's functions are called from the worker thread only.
 * Sending: the radio's own voice TX of memory T6 (made 7 s of silence by the AFSK library's
 * ic_afsk_prepare, as the FM table does), asked for through the SDK (ic_tx_request: it does all
 * its checks, and mj_air.h's before it; frequency, mode and power never change), its audio replaced in the hook audio.tx by
 * the FT4 wave from 0.5 s on (the part's generator). A station heard near my tone in the last slot of the
 * same parity: the SDK is told that the channel is busy (as FT8 does) and gives the slot up; it is received
 * in then (only a slot I was on the air in is not).
 * What was heard last is kept for the tests in mj_ft4_ndec, mj_ft4_last (a message), mj_ft4_text (a text).
 * Nothing here is for the tests alone: the receiver without a table is begun by them from outside, at
 * the entry of mj_ft4_work. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "ic705.h"
#include "mj_ft4.h"
#include "ic705_afsk.h"
#include "mj_ft4t.h"
#include "mj_net.h"
#include "mj_air.h"

#define RING 2048u                       /* 256 ms at 8 kHz: the worker may be away while it decodes */

void *mj_ft4_blk[8];                     /* the part's malloc's blocks (parts/ft4_glue.c): taken once, kept */
uint32_t mj_ft4_blksz[8];
static uint8_t *mem;                     /* the ring and one symbol of floats: taken once, kept */

volatile uint32_t mj_ft4_on, mj_ft4_ndec, mj_ft4_nslot, mj_ft4_dec_ticks, mj_ft4_err;
volatile uint8_t mj_ft4_last[9];
volatile char mj_ft4_text[40];
volatile uint32_t mj_ft4_flags;          /* tests: ft4_net_sig (hold, tables heard, picked, another table heard, range) */
uint32_t ft4_net_sig(void);
static int16_t *volatile ring;
volatile uint32_t mj_ft4_wr;              /* samples written by the hook (tests) */
#define wr mj_ft4_wr
uint32_t mj_ft4_rd, mj_ft4_fed;
#define rd mj_ft4_rd
#define fed mj_ft4_fed
static mjf_rx *rx;
static float *frame;                     /* one symbol, in the kept block too (the module's RAM is full) */

/* the part's functions (read from MJFT4.ICP by the worker) */
static mjf_rx *(*p_rx_new)(float, float);
static void (*p_rx_tune)(mjf_rx *, float);
static uint8_t rx_reg;                   /* the audio range the receiver is in (mj_ft4t.h MJT_NREG) */
static int (*p_rx_frame)(const mjf_rx *);
static void (*p_rx_feed)(mjf_rx *, const float *);
static int (*p_rx_decode)(mjf_rx *, mjf_heard_fn, void *);
static void (*p_mem_reset)(void);
static int (*p_tones_msg)(const mjf_msg *, uint8_t *);
static void (*p_gen_start)(mjf_gen *, const uint8_t *, float);
static float (*p_gen_next)(mjf_gen *);

#define TICKS_MS(ms) ((ms) * 16u / 10u)      /* ui.tick periods: about 1.6 a ms (mj_ft4_dec_ticks / 1.6 = ms) */
static uint8_t utc_st, utc_sec;          /* the slots on the clock: 1 read the second, 2 wait for it to change */
static uint32_t utc_at;
volatile uint32_t mj_ft4_utc;            /* tests: ms into the slot when the second changed, | 1 << 31 given up */

/* sending */
#define TX_LEAD 4000u                    /* 0.5 s of silence before the wave (the standard's start) */
static mjf_gen *gen;                     /* in the kept block */
static volatile uint32_t tx_on, tx_ask;  /* tx_ask: the worker made the wave ready, ui.tick asks */
static volatile int32_t tx_n;            /* samples since the slot's start (TX_FIRST: not counted yet) */
#define TX_FIRST (-0x7FFFFFFF)
static volatile uint32_t bnd;            /* the receive sample where the slot being sent in began */
static volatile int tx_h;
static volatile uint8_t tx_near;         /* a station near the tone of the wave made ready: the channel is busy */
static volatile uint8_t unsent;          /* the last one asked for did not go out: 1 the channel was busy, 2 else */
volatile uint32_t mj_ft4_tx_sent, mj_ft4_tx_err, mj_ft4_voice_ready;

/* ==== the FT4 table through the same seven calls as the FM and DV tables (ui_main.c's np) ==== */

volatile uint32_t mjft4;                 /* the table's radio is FT4 (the setting ft4) */
volatile uint32_t mj_ft4_slot, mj_ft4_shift, mj_ft4_state;   /* tests, the screen */
static mjt *T;                           /* taken once (ic_alloc), kept */
/* tests: where the table is and where its record lies in it: the table, offsetof have, offsetof log */
uint32_t mj_ft4_tp[4];                   /* [2]: offsetof table; [3]: a slot's texts heard (got->t, 4 x 40) */
static mjn *N;                           /* the screen's table record (ui_main.c's net) */
static mjn_event_fn N_ev;
static void (*p_init)(mjt *, int, int, const char *, const uint8_t *, const mj_rules *, mj_game *, mjt_choose_fn, void *);
static void (*p_events)(mjt *, mjt_event_fn, void *);
static void (*p_start_now)(mjt *);
static void (*p_new_table)(mjt *);
static void (*p_go)(mjt *, int);
static void (*p_pick)(mjt *, int);
static int (*p_send)(mjt *, uint32_t, mjf_msg *, char *, int *, float *);
static void (*p_heard)(mjt *, const mjf_msg *, const float *, int, const char *const *, const float *, int);
static int (*p_tones_text)(const char *, uint8_t *);
/* this slot's catch */
typedef struct { mjf_msg m[8]; char t[4][40]; float hz[4], m_hz[8]; mjt_air air; } got_s;   /* a slot's heard, in the kept block */
static got_s *got;
static int got_n, got_nt;
static uint32_t tx_slot = 0xFFFFFFFFu;   /* the last slot I was on the air in (IC_TX_ON): nothing heard in it */
/* a person's choice: what the engine asked, what was picked */
static mj_action ask_a[32];
static volatile int ask_n, ask_seat = -1, pick = -1;
static uint16_t ask_id;
#define SEC0 0.65f                       /* where a station's message starts in its slot: 0.5 s + the voice TX's start */


__attribute__((target("general-regs-only")))
void on_ft4_audio(const int16_t *s)
{
    int16_t *const r = ring;
    uint32_t w;
    int i;
    if (!r) return;
    w = wr;
    for (i = 0; i < IC_AUDIO_RX_BLOCK; i += 6) {
        int32_t sum = s[i] + s[i + 1] + s[i + 2] + s[i + 3] + s[i + 4] + s[i + 5];
        r[w % RING] = (int16_t)(sum / 6);
        w++;
    }
    wr = w;
}

/* audio.tx: the radio's voice TX asks for its next samples (8 kHz); ours while sending */
void on_ft4_tx(int16_t *s)
{
    int i;
    if (!tx_on) return;
    if (tx_n == TX_FIRST) {                      /* the wave at the slot's start + 0.5 s, counted in receive samples */
        int32_t e = (int32_t)(wr - bnd);         /* (the receiver stops when the TX starts): the time the request */
        tx_n = e < -4000 ? -4000 : e > (int32_t)TX_LEAD ? (int32_t)TX_LEAD : e;   /* and the TX took is not in it */
    }
    for (i = 0; i < IC_AUDIO_TX_BLOCK; i++, tx_n++)
        s[i] = tx_n < (int32_t)TX_LEAD ? 0 : (int16_t)(p_gen_next(gen) * 16384.0f);
}

static void table_heard(void *ctx, int is_msg, const mjf_msg *m, const char *text, float hz, float sec);
static void table_slot(void);
static void heard(void *ctx, int is_msg, const mjf_msg *m, const char *text, float hz, float sec)
{
    int i;
    (void)ctx; (void)hz; (void)sec;
    mj_ft4_ndec++;
    if (is_msg) for (i = 0; i < 9; i++) mj_ft4_last[i] = m->b[i];
    else { for (i = 0; i < 39 && text[i]; i++) mj_ft4_text[i] = text[i]; mj_ft4_text[i] = 0; }
}

/* the receiver to range r: between slots only (before any audio of the next one is fed) */
static void rx_range(int r)
{
    if (r == rx_reg) return;
    p_rx_tune(rx, MJT_RX_LO(r));
    rx_reg = (uint8_t)r;
}

/* on: read the part and start receiving; the ring and the receiver live in the kept block (never inlined: the
 * tests go in here from outside) */
int mj_ft4_start(void);
__attribute__((noinline)) int mj_ft4_start(void)
{
    if (!mem) {
        mem = (uint8_t *)ic_alloc(RING * 2u + MJF_SPS * 4u + (uint32_t)sizeof(mjf_gen) + (uint32_t)sizeof(got_s));
        if (!mem) { mj_ft4_err = 1; ic_log_u32("mj.ft4_no_memory", ic_alloc_left()); return -1; }
    }
    if (ic_part_load(IC_PART_MJFT4) < 0) { mj_ft4_err = 2; ic_log("mj.ft4_no_part"); return -1; }
    p_rx_new = ic_part_fn(IC_PART_MJFT4_MJF_RX_NEW);
    p_rx_tune = ic_part_fn(IC_PART_MJFT4_MJF_RX_TUNE);
    p_rx_frame = ic_part_fn(IC_PART_MJFT4_MJF_RX_FRAME);
    p_rx_feed = ic_part_fn(IC_PART_MJFT4_MJF_RX_FEED);
    p_rx_decode = ic_part_fn(IC_PART_MJFT4_MJF_RX_DECODE);
    p_mem_reset = ic_part_fn(IC_PART_MJFT4_FT4_MEM_RESET);
    p_tones_msg = ic_part_fn(IC_PART_MJFT4_MJF_TONES_MSG);
    p_gen_start = ic_part_fn(IC_PART_MJFT4_MJF_GEN_START);
    p_gen_next = ic_part_fn(IC_PART_MJFT4_MJF_GEN_NEXT);
    p_mem_reset();
    rx = p_rx_new(MJT_RX_LO(0), MJT_RX_HI(0));
    if (!rx) { mj_ft4_err = 3; ic_log_u32("mj.ft4_no_rx", ic_alloc_left()); return -1; }
    rx_reg = 0;
    rx_range(1);                                 /* a table's own: ft4_net_init, then each slot */
    rd = wr = fed = 0;
    frame = (float *)(mem + RING * 2u);
    gen = (mjf_gen *)(mem + RING * 2u + MJF_SPS * 4u);
    got = (got_s *)(mem + RING * 2u + MJF_SPS * 4u + sizeof(mjf_gen));
    mj_ft4_tp[3] = (uint32_t)got->t;
    ring = (int16_t *)mem;
    ic_log_u32("mj.ft4_heap_left", ic_alloc_left());
    mj_ft4_on = 1;
    return 0;
}

/* the wave of the slot now beginning, on my tone: ic_tx_request only from ui.tick (mj_ft4_tick) */
static void wave_ready(const uint8_t *tones, float hz)
{
    p_gen_start(gen, tones, hz);
    tx_n = TX_FIRST;
    tx_near = (uint8_t)mjt_air_busy(&got->air, mj_ft4_slot, hz);
    tx_ask = 1;
}

/* ui.tick: ask for the voice TX the worker made ready */
void mj_ft4_tick(void)
{
    struct ic_tx_req r = { IC_TX_VOICE, 5, 0, 7000u, 1000u, 0 };   /* T6: 7 s at most */
    int h;
    if (tx_on && ic_tx_state_of(tx_h) == IC_TX_WAITING && !mj_air_here()) {   /* tx_watch sees its end */
        ic_tx_end(tx_h);
        mjdv_err = MJ_E_FREQ;
    }
    if (!tx_ask) return;
    tx_ask = 0;
    if (!mj_air_here()) {                        /* not sent: the table asks again in a later slot */
        mj_ft4_tx_err = 5;
        mjdv_err = MJ_E_FREQ;
        unsent = 2;
        ic_log("mj.ft4_tx_other_freq");
        return;
    }
    ic_tx_channel_busy(tx_near);                 /* busy: given up within 1 s (IC_TX_E_BUSY), this slot is not sent */
    h = ic_tx_request(&r);
    mjdv_err = h > 0 ? 0 : h;                    /* for the screen */
    if (h <= 0) { unsent = 2; mj_ft4_tx_err = 3; ic_log_u32("mj.ft4_tx_refused", (uint32_t)h); return; }
    tx_h = h;
    tx_on = 1;
}

/* the sending: ended when the wave is out (or the radio stopped it) */
static void tx_watch(void)
{
    int st;
    if (!tx_on) return;
    st = ic_tx_state_of(tx_h);
    if (st == IC_TX_ON) tx_slot = mj_ft4_slot;   /* not at the request: one given up leaves the slot to be heard */
    if (tx_n >= (int32_t)(TX_LEAD + MJF_WAVE + 800u) && st == IC_TX_ON) ic_tx_end(tx_h);   /* 0.1 s after the wave */
    if (st != IC_TX_WAITING && st != IC_TX_ON) {
        if (st != IC_TX_DONE) unsent = st == IC_TX_E_BUSY ? 1 : 2;
        tx_on = 0;
        if (st == IC_TX_DONE) mj_ft4_tx_sent++; else { mj_ft4_tx_err = 4; if (mjdv_err != MJ_E_FREQ) mjdv_err = st; }
        ic_log_u32("mj.ft4_tx_end", (uint32_t)st);
    }
}

/* the worker, every pass: feed whole symbols; at each 7.5 s of samples, decode */
void mj_ft4_work(void)
{
    if (!mj_ft4_on) return;
    tx_watch();
    if (utc_st) {                                /* the slots at :00, :07.5, ... of the radio's clock */
        struct ic_clock c;
        ic_clock(&c);
        if (utc_st == 1) { utc_sec = c.sec; utc_at = ic_tick_count(); utc_st = 2; }
        else if (c.sec != utc_sec) {             /* the second began now (to a worker's pass, 20 ms) */
            uint32_t ms = ((uint32_t)c.min * 60u + c.sec) * 1000u % 7500u;   /* since the slot's start */
            fed = rd - wr + ms * 8u;             /* the samples read since then (the ring's not read yet: before) */
            mj_ft4_utc = ms;
            utc_st = 0;
            ic_log_u32("mj.ft4_utc", ms);
        } else if (ic_tick_count() - utc_at > TICKS_MS(3000u)) { utc_st = 0; mj_ft4_utc = 1u << 31; ic_log("mj.ft4_no_clock"); }
    }
    while (wr - rd >= MJF_SPS) {
        uint32_t i, t0;
        if (wr - rd > RING) { rd = wr - MJF_SPS; mj_ft4_err = 4; }   /* the worker was away too long */
        for (i = 0; i < MJF_SPS; i++) frame[i] = ring[(rd + i) % RING] * (1.0f / 32768.0f);
        rd += MJF_SPS;
        p_rx_feed(rx, frame);
        fed += MJF_SPS;
        if ((int32_t)fed >= (int32_t)MJF_SLOT) {
            fed -= MJF_SLOT;
            t0 = ic_tick_count();
            p_rx_decode(rx, N ? table_heard : heard, 0);
            mj_ft4_dec_ticks = ic_tick_count() - t0;
            mj_ft4_nslot++;
            bnd = rd - fed;                      /* the slot now beginning (moved by a guest's shift) */
            if (N) {
                table_slot();                    /* p_send in it: the range for the slot now beginning */
                rx_range(T->region);             /* (the one decoded was still in the old range) */
            }
        }
    }
}

static void table_heard(void *ctx, int is_msg, const mjf_msg *m, const char *text, float hz, float sec)
{
    (void)ctx;
    heard(0, is_msg, m, text, hz, sec);
    if (is_msg && got_n < 8) { got->m[got_n] = *m; got->m_hz[got_n++] = hz; }
    else if (!is_msg && got_nt < 4) {
        int i;
        for (i = 0; i < 39 && text[i]; i++) got->t[got_nt][i] = text[i];
        got->t[got_nt][i] = 0;
        got->hz[got_nt++] = hz;
    }
    /* the slots' start, from the host's messages (its range's lowest tone): a guest moves its own by the difference */
    if (T && !T->host && hz > MJT_HZ(T->region, 0) - 50.0f && hz < MJT_HZ(T->region, 0) + 50.0f) {
        int32_t d = (int32_t)((sec - SEC0) * 8000.0f);
        ic_log_u32("mj.ft4_d", (uint32_t)d);
        if (d > 400 || d < -400) { fed = (uint32_t)((int32_t)fed - d); mj_ft4_shift++; }
    }
}

static int table_choose(void *ctx, const mj_game *g, int seat, const mj_action *acts, int n)
{
    int k;
    (void)ctx; (void)g;
    if (n > 32) n = 32;
    if (ask_seat != seat || ask_n != n || memcmp(ask_a, acts, (size_t)n * sizeof acts[0])) {
        memcpy(ask_a, acts, (size_t)n * sizeof acts[0]);
        ask_n = n;
        ask_seat = seat;
        ask_id++;
        pick = -1;
    }
    if (pick < 0) return -1;
    k = pick;
    pick = -1;
    ask_seat = -1;
    ask_n = 0;
    return k;
}

static void table_event(void *ctx, int e, int seat, const mj_action *a, const uint8_t *d)
{
    (void)ctx;
    if (N && e <= MJT_E_HAND_START) {
        N->seat = T->state >= MJT_PLAY ? T->seat : 0xFF;
        N->state = MJN_S_PLAY;
        if (T->watch) N->watching = 2;
    }
    if (N && e == MJT_E_WATCH_LOST) N->watching = 0;
    if (N_ev) N_ev(0, e, seat, a, d);              /* the same numbers as MJN_E_* (ABORT 'N': the table closed) */
}

/* at each slot's end: what was heard to the table; then what it sends in the next slot */
static uint8_t bye;                      /* leaving: 1 my call sign wanted at the next slot, 2 it is being sent */
static uint32_t bye_at;
static mjt_id id_was;                    /* before the last one asked for, which was my call sign when id_sent */
static uint8_t id_sent;

static void table_slot(void)
{
    const char *texts[4];
    mjf_msg m;
    char text[40];
    int is_text, i;
    float hz;
    if (unsent) {                                /* my call sign did not go out: still owed (T's 10 minutes) */
        if (id_sent) mjt_id_owed(T, id_was);
        if (bye == 2 && unsent == 1) bye = 1;    /* leaving, and the tone was in use: in the next slot */
        unsent = 0;
    }
    id_sent = 0;
    for (i = 0; i < got_nt; i++) texts[i] = got->t[i];
    if (tx_slot == mj_ft4_slot) got_n = got_nt = 0;   /* on the air: nothing to hear */
    else mjt_air_heard(&got->air, mj_ft4_slot, T->table, got->m, got->m_hz, got_n, got->hz, got_nt);
    p_heard(T, got->m, got->m_hz, got_n, texts, got->hz, got_nt);
    got_n = got_nt = 0;
    mj_ft4_slot++;
    if (bye) {                                   /* leaving: only my call sign, then nothing */
        uint8_t tones[MJF_NN];
        size_t l = strlen(T->call);
        if (bye == 1 && !tx_on && !tx_ask) {
            int d = T->table >= 1000 ? 4 : T->table >= 100 ? 3 : T->table >= 10 ? 2 : 1;
            memcpy(text, T->call, l); memcpy(text + l, " MJ", 4);
            if (T->table && l + 4 + (size_t)d <= 13) {   /* "X MJ-140", as the identification (13 at most) */
                unsigned v = T->table;
                text[l + 3] = '-';
                text[l + 4 + d] = 0;
                while (d--) { text[l + 4 + d] = (char)('0' + v % 10); v /= 10; }
            }
            if (p_tones_text(text, tones) == 0)
                wave_ready(tones, MJT_HZ(T->region, T->watch ? 4 : T->order & 3));   /* an onlooker's tone, else my order's */
            bye = 2;
            ic_log("mj.ft4_bye");
        }
        return;
    }
    id_was = mjt_id_keep(T);
    if (p_send(T, mj_ft4_slot, &m, text, &is_text, &hz) == 1) {
        uint8_t tones[MJF_NN];
        id_sent = (uint8_t)is_text;
        if ((is_text ? p_tones_text(text, tones) : p_tones_msg(&m, tones)) == 0 && !tx_on && !tx_ask) wave_ready(tones, hz);
    }
    mj_ft4_state = T->state | (uint32_t)T->nst << 8 | (uint32_t)T->have << 16;   /* tests: state, stations, entries */
}

static void sync_net(mjn *n)
{
    static const uint8_t ST[7] = {MJN_S_IDLE, MJN_S_RECRUIT, MJN_S_JOINING, MJN_S_SETUP, MJN_S_PLAY, MJN_S_OVER, MJN_S_ABORT};
    int o, s;
    if (!T) return;
    n->state = ST[T->state < 7 ? T->state : 6];
    mj_ft4_flags = ft4_net_sig();
    n->role = T->host ? MJN_HOST : T->watch ? MJN_WATCH : MJN_GUEST;
    n->watching = !T->watch ? 0 : T->state == MJT_PLAY ? 2 : T->state == MJT_OVER ? 3 : 0;   /* an onlooker with the wall */
    n->table = T->table;
    n->seat = T->state >= MJT_PLAY ? T->seat : 0xFF;
    n->ncall = T->host && T->state == MJT_RECRUIT ? T->nst : (T->nst ? T->nst : 1);
    for (o = 0; o < 4; o++) {            /* the stations by order: mine is my call sign, the others a number */
        if (o == T->order) memcpy(n->call[o], T->call, MJN_CALL);
        else if (T->calls[o][0]) memcpy(n->call[o], T->calls[o], MJN_CALL);   /* heard in its identification */
        else { memcpy(n->call[o], "STATION ", 8); n->call[o][7] = (char)('1' + o); }
        n->call[o][MJN_CALL] = 0;
    }
    n->subst = 0;
    for (s = 0; s < 4; s++) {
        n->call_of[s] = T->order_of[s] == 0xFF ? 0 : T->order_of[s];
        if (T->state >= MJT_PLAY && T->order_of[s] == 0xFF) n->subst |= (uint8_t)(1 << s);
    }
    n->cpu = n->subst;                   /* no station there: the CPU plays it all game */
    n->next = T->have;
    n->hand_no = T->g ? T->g->hand_count : 0;
}

void ft4_net_init(mjn *n, int role, const mjn_link *lk, mj_game *g, const mj_rules *r, const char *call,
                  const uint8_t *rnd16, int opts, mjn_event_fn ev, void *ctx)
{
    (void)lk; (void)opts; (void)ctx;
    memset(n, 0, sizeof *n);
    N = n;
    N_ev = ev;
    n->state = MJN_S_ABORT;
    if (!T && !(T = (mjt *)ic_alloc(sizeof *T))) { ic_log("mj.ft4_no_table"); return; }
    mj_ft4_tp[0] = (uint32_t)T;
    mj_ft4_tp[1] = (uint32_t)offsetof(mjt, have) | (uint32_t)offsetof(mjt, log) << 16;
    mj_ft4_tp[2] = (uint32_t)offsetof(mjt, table);
    if (!mj_ft4_on && mj_ft4_start()) return;
    memset(&got->air, 0, sizeof got->air);
    unsent = id_sent = 0;
    utc_st = 1;                                  /* the slots on the clock first */
    if (!mj_ft4_voice_ready) {           /* T6 made 7 s of silence (put back on leaving); an onlooker too: */
        mj_ft4_voice_ready = (uint32_t)ic_afsk_prepare(5, 7);            /* it asks for what it missed */
        if (!mj_ft4_voice_ready) { mj_ft4_tx_err = 1; ic_log("mj.ft4_no_voice"); }
    }
    p_init = ic_part_fn(IC_PART_MJFT4_MJT_INIT);
    p_events = ic_part_fn(IC_PART_MJFT4_MJT_EVENTS);
    p_start_now = ic_part_fn(IC_PART_MJFT4_MJT_START_NOW);
    p_send = ic_part_fn(IC_PART_MJFT4_MJT_SEND);
    p_heard = ic_part_fn(IC_PART_MJFT4_MJT_HEARD);
    p_tones_text = ic_part_fn(IC_PART_MJFT4_MJF_TONES_TEXT);
    p_new_table = ic_part_fn(IC_PART_MJFT4_MJT_NEW_TABLE);
    p_go = ic_part_fn(IC_PART_MJFT4_MJT_GO);
    p_pick = ic_part_fn(IC_PART_MJFT4_MJT_PICK);
    p_init(T, role == MJN_HOST ? 1 : role == MJN_WATCH ? MJT_WATCH : 0, 0, call, rnd16, r, g, table_choose, 0);
    p_events(T, table_event, 0);
    rx_range(T->region);                         /* nothing fed yet: the first slot in the table's range */
    ask_seat = -1; ask_n = 0; pick = -1;
    got_n = got_nt = 0;
    mj_ft4_slot = 0;
    tx_slot = 0xFFFFFFFFu;
    sync_net(n);
}

void ft4_net_poll(mjn *n) { sync_net(n); }

int ft4_net_need_choice(mjn *n, mj_action *acts, int max, uint32_t *ms_left, uint16_t *id)
{
    int k = ask_n < max ? ask_n : max;
    (void)n;
    if (ask_seat < 0 || !T || ask_seat != T->seat) return 0;
    memcpy(acts, ask_a, (size_t)k * sizeof acts[0]);
    *ms_left = 600000u;                  /* no clock on the person (the table waits) */
    *id = ask_id;
    return k;
}

int ft4_net_choose(mjn *n, const mj_action *a)
{
    int i;
    (void)n;
    for (i = 0; i < ask_n; i++)
        if (ask_a[i].type == a->type && ask_a[i].tile == a->tile && ask_a[i].t1 == a->t1 && ask_a[i].t2 == a->t2) {
            pick = i;
            return 0;
        }
    return -1;
}

int ft4_net_start_now(mjn *n) { (void)n; if (T && T->host) p_start_now(T); return 0; }
int ft4_net_new_table(mjn *n) { (void)n; if (!T || !T->host) return -1; p_new_table(T); return 0; }   /* closed at the next slot */

/* other tables on this frequency for the table's screen */
int ft4_net_hold(void) { return T && T->host && T->state == MJT_RECRUIT ? T->hold : 0; }   /* 1 listening, 2 every range taken */
void ft4_net_go(int again) { if (T) p_go(T, again); }
/* another table heard in the last 2 minutes: its number (0 unknown) and its host's call sign ("" unknown) */
int ft4_net_other(uint16_t *table, const char **call)
{
    if (!T || !T->n_other || T->slot - T->other_slot >= 16u) return 0;
    *table = T->other_table;
    *call = T->other_call;
    return 1;
}
/* my table's audio range (0..MJT_NREG - 1; a host listening: the one it listens in), -1 without a table */
int ft4_net_region(void) { return T && T->table ? T->region : -1; }
/* the tables heard calling, when its person picks one (2 or more, none picked yet, every range listened
 * to once): their count, numbers, hosts' call signs and ranges */
int ft4_net_tables(uint16_t table[4], const char *call[4], uint8_t region[4])
{
    int i;
    if (!T || T->host || T->picked || T->ncand < 2 || T->state != MJT_IDLE || T->table || T->scanned < MJT_NREG) return 0;
    for (i = 0; i < T->ncand; i++) { table[i] = T->cand_table[i]; call[i] = T->cand_call[i]; region[i] = T->cand_region[i]; }
    return T->ncand;
}
void ft4_net_pick(int i) { if (T) p_pick(T, i); }
/* what the table's screen shows changed: hold (bits 0-1), tables heard (2-4), picked (5), another table heard
 * (6), hosts' call signs heard (7-9), my table's range + 1 (10-11), the tables to choose from shown (12) */
uint32_t ft4_net_sig(void)
{
    uint16_t tb[4];
    const char *c[4];
    uint8_t r[4];
    uint32_t i, named = 0;
    if (!T) return 0;
    for (i = 0; i < T->ncand; i++) named += T->cand_call[i][0] != 0;   /* a host's call sign heard since */
    return (uint32_t)ft4_net_hold() | (uint32_t)T->ncand << 2 | (uint32_t)T->picked << 5 |
           (uint32_t)ft4_net_other(tb, c) << 6 | named << 7 | (uint32_t)(ft4_net_region() + 1) << 10 |
           (uint32_t)(ft4_net_tables(tb, c, r) >= 2) << 12;
}
int ft4_net_waiting_for(const mjn *n)
{
    (void)n;
    if (!T || T->state != MJT_PLAY || !T->g) return -1;
    return T->g->phase == MJ_PH_TURN ? T->g->turn : -1;
}

/* leaving the table: no more sending, the receiver stops, T6 put back */
/* leaving the table: 1 = my call sign is sent first (in the next slot; ft4_net_bye_done tells when it
 * is out), 0 = nothing to send (this station never sent, or it identified at the game's end) */
int ft4_net_bye(void)
{
    if (!T || !N || !mj_ft4_on || (!mj_ft4_tx_sent && !tx_on && !tx_ask)) return 0;
    if (T->state == MJT_OVER && T->end_id) return 0;
    bye = 1;
    bye_at = ic_tick_count();
    return 1;
}

int ft4_net_bye_done(void)
{
    if (ic_tick_count() - bye_at > TICKS_MS(25000u)) return 1;   /* 25 s at most: a message already going out, */
                                                                  /* a slot's wait, 0.5 s and the wave: about 21 s */
    return bye == 2 && !tx_on && !tx_ask && unsent != 1;
}

void ft4_net_stop(void)
{
    bye = 0;
    if (tx_on) ic_tx_end(tx_h);
    tx_on = tx_ask = 0;
    ic_tx_channel_busy(0);
    ring = 0;
    mj_ft4_on = 0;
    if (mj_ft4_voice_ready) { ic_afsk_restore(); mj_ft4_voice_ready = 0; }
    N = 0;
}
