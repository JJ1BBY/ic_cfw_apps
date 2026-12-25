/* SPDX-License-Identifier: MIT */
/* The link of the table over the air (mj_net.h), DV or FM.
 * FM (mjfm = 1, the setting fm): 1200 bps AFSK through the common
 * AFSK library (AFSK.ICL): the line goes out twice as one AX.25 UI frame (APZMJ <- the table's
 * call sign) by ic_afsk_send on voice memory T6, the radio's own voice TX; frames received are
 * handed to the same line assembly as the DV slow data; the air is busy while the library hears
 * a packet (DCD). Frequency and mode are never changed (the user sets FM).
 * Receiving: the resident part's hook dv.slowdata hands over the bytes of every D-STAR slow-data
 * block the radio receives (simple data, 1..5 bytes); they are put together into lines (ending in
 * CR or LF) for mj_net, and every line is also written to C:\IC-705\MJDVRX.TXT while the game is
 * open. Sending: mj_net hands a line over (worker thread); ui.tick
 * asks the SDK's common transmit request for it (IC_TX_DV: the SDK queues the
 * line twice in the radio's own DV data queue and the radio keys by itself, "DV data TX" Auto),
 * one line at a time, and watches it to its end. The air is busy while our request waits or is
 * on the air and for 0.4 s after any slow-data block was received (also told to the SDK, so a
 * request waits for a clear channel). A refused request drops the line (the table asks for it
 * again); the reason is kept for the screen (mjdv_err).
 * Nothing here is for the tests: where one carries the lines itself it answers from outside at the entries
 * of ic_tx_request, ic_tx_state_of and dv_busy. */
#include <stdint.h>
#include <string.h>
#include "ic705.h"
#include "mj_net.h"
#include "mj_air.h"
#include "ic705_afsk.h"

#define RXN 8
volatile uint32_t mjdv_rx_head, mjdv_rx_tail; /* received lines: the port writes at tail, we read at head */
volatile uint32_t mjdv_rx_len[RXN];
volatile char mjdv_rx[RXN][MJN_MAXLINE];
volatile uint32_t mjdv_sent;                 /* lines handed over (tests) */
volatile uint32_t mjdv_rx_bytes, mjdv_rx_lines, mjdv_rx_drop;   /* the hook (tests, the screen) */
/* sending through the SDK: the line waiting for ui.tick, the request on the air, the last
 * refusal (IC_TX_E_*, 0 = none since the last line went out), counts (tests, the screen) */
static char txq[MJN_MAXLINE + 1];
static volatile uint32_t txq_len;
static int tx_h;
static uint8_t tx_moved;                    /* ended while it waited: the check of mj_air.h */
volatile int32_t mjdv_err;
volatile uint32_t mjdv_tx_ok, mjdv_tx_bad, mjdv_own;
static volatile int8_t tx_res;              /* the last line taken: 0 waits or on the air, 1 sent, -1 refused */
static volatile uint32_t rx_at, rx_any;     /* tick of the last received block */
extern volatile uint32_t mjft4;              /* the FT4 table (ui_ft4.c): it says itself when its tone is in use */
volatile uint32_t mjfm, mjfm_on, mjfm_rx;    /* FM chosen; T6 prepared and listening; frames taken */
char mjfm_call[MJN_CALL + 1];                /* the AX.25 source: the table's call sign */

/* ---- receiving: hook dv.slowdata (the radio's DV task) ---- */
static char asm_buf[MJN_MAXLINE];
static uint32_t asm_n, asm_bad;
#define LOGN 1024u
static char logq[LOGN];                      /* received lines for the SD file: the hook writes, the worker reads */
static volatile uint32_t log_w, log_r;

static void put_line(const char *l, uint32_t n)
{
    uint32_t t = mjdv_rx_tail, i;
    if (log_w - log_r + n + 1u <= LOGN) {
        for (i = 0; i < n; i++) logq[(log_w + i) % LOGN] = l[i];
        logq[(log_w + n) % LOGN] = '\n';
        log_w += n + 1u;
    }
    mjdv_rx_lines++;
    if (asm_bad) return;                     /* not a line of the table: only logged */
    if (t - mjdv_rx_head >= RXN) { mjdv_rx_drop++; return; }
    for (i = 0; i < n; i++) mjdv_rx[t % RXN][i] = l[i];
    mjdv_rx_len[t % RXN] = n;
    mjdv_rx_tail = t + 1;
}

void on_dv_slowdata(const uint8_t *b, uint32_t n)
{
    uint32_t i;
    mjdv_rx_bytes += n;
    rx_at = ic_tick_count();
    rx_any = 1;
    for (i = 0; i < n; i++) {
        uint8_t c = b[i];
        if (c == '\n' || c == '\r') {
            if (asm_n) put_line(asm_buf, asm_n);
            asm_n = asm_bad = 0;
            continue;
        }
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'))) asm_bad = 1;
        if (asm_n < MJN_MAXLINE) asm_buf[asm_n++] = (char)(c >= 0x20 && c < 0x7F ? c : '.');
        else asm_bad = 1;
    }
}

/* the worker: write what was received to the SD file (call from the module's thread) */
void mj_dvport_log(void)
{
    char buf[256];
    uint32_t n = 0;
    int h;
    while (log_r + n != log_w && n < sizeof buf) { buf[n] = logq[(log_r + n) % LOGN]; n++; }
    if (!n) return;
    h = ic_file_open("C:\\IC-705\\MJDVRX.TXT", 2);
    if (h < 0) h = ic_file_open("C:\\IC-705\\MJDVRX.TXT", 1);
    if (h < 0) return;
    ic_file_write(h, buf, n);
    ic_file_close(h);
    log_r += n;
}

/* the worker: on = 1 while an FM table is open (T6 silent, the user's recording set aside, the
 * receiver on), 0: all back; frames received -> lines */
void mj_fmport_work(int on)
{
    uint8_t b[IC_AFSK_FRAME_MAX + 1];
    int n, i;
    if (on && !mjfm_on) { ic_afsk_prepare(5, 4); ic_afsk_listen(1); mjfm_on = 1; }
    if (!on && mjfm_on) { ic_afsk_listen(0); ic_afsk_restore(); mjfm_on = 0; }
    while (mjfm_on && (n = ic_afsk_recv(b, IC_AFSK_FRAME_MAX)) > 0) {
        for (i = 0; i < n && !(b[i] & 1); i++) ;   /* the addresses end with bit 0 set */
        i += 3;                                    /* that byte, control, PID */
        if (i >= n) continue;
        mjfm_rx++;
        b[n] = '\r';
        on_dv_slowdata(b + i, (uint32_t)(n - i + 1));
    }
}

#define RX_HOLD 640u                         /* 0.4 s of ui.tick after a received block */
static int rx_recent(void) { return rx_any && ic_tick_count() - rx_at < RX_HOLD; }

static int dv_send(void *ctx, const char *line, int len, int copies)
{
    int i;
    (void)ctx; (void)copies;                 /* the SDK sends it twice */
    if (txq_len || mjdv_own || len <= 0 || len > MJN_MAXLINE) return 1;
    for (i = 0; i < len; i++) txq[i] = line[i];
    txq[len] = 0;
    tx_res = 0;
    txq_len = (uint32_t)len;                 /* ui.tick asks for it */
    mjdv_sent++;
    return 0;
}

static int dv_result(void *ctx)
{
    (void)ctx;
    return tx_res;
}

static int dv_recv(void *ctx, char *buf, int max)
{
    uint32_t h = mjdv_rx_head;
    int n, i;
    (void)ctx;
    if (h == mjdv_rx_tail) return 0;
    n = (int)mjdv_rx_len[h % RXN];
    if (n > max) n = max;
    for (i = 0; i < n; i++) buf[i] = mjdv_rx[h % RXN][i];
    mjdv_rx_head = h + 1;
    return n;
}

static uint32_t dv_now(void *ctx)
{
    uint32_t t = ic_tick_count();            /* 1,600 a second */
    (void)ctx;
    return t / 8u * 5u + (t & 7u) * 5u / 8u;
}

static int dv_busy(void *ctx)
{
    (void)ctx;
    return txq_len || mjdv_own || (mjfm ? ic_afsk_busy() : rx_recent());
}

/* ui.tick: ask for the waiting line, follow the request to its end */
void mj_dvport_tick(void)
{
    if (!mjfm && !mjft4) ic_tx_channel_busy(rx_recent());
    if (tx_h) {
        int s = ic_tx_state_of(tx_h);
        if (s == IC_TX_WAITING && !mj_air_here()) { tx_moved = 1; ic_tx_end(tx_h); s = ic_tx_state_of(tx_h); }
        if (s == IC_TX_WAITING || s == IC_TX_ON) return;
        if (s == IC_TX_DONE) { mjdv_tx_ok++; tx_res = 1; }
        else { mjdv_tx_bad++; mjdv_err = tx_moved ? MJ_E_FREQ : s; tx_res = -1; }
        tx_h = 0;
        tx_moved = 0;
        mjdv_own = 0;
    }
    if (txq_len) {
        int h;
        if (!mj_air_here()) h = MJ_E_FREQ;
        else if (mjfm) {                              /* APZMJ <- call, UI, no layer 3, the line */
            static uint8_t fr[IC_AFSK_TX_MAX];
            const char *c = mjfm_call, *d = "APZMJ ";
            uint32_t i;
            for (i = 0; i < 6; i++) { fr[i] = (uint8_t)(d[i] << 1); fr[7 + i] = (uint8_t)((*c ? *c++ : ' ') << 1); }
            fr[6] = 0x60; fr[13] = 0x61; fr[14] = 0x03; fr[15] = 0xF0;
            for (i = 0; i < txq_len; i++) fr[16 + i] = (uint8_t)txq[i];
            i += 16;
            {
                struct ic_afsk_send s = { 5, { fr, fr }, { i, i }, 0, 0, 0, 300, 0, 10000u };
                h = ic_afsk_send(&s);
            }
        } else {
            struct ic_tx_req r = { IC_TX_DV, 0, 300, 20000u, 10000u, txq };
            h = ic_tx_request(&r);
        }
        if (h > 0) { tx_h = h; mjdv_own = 1; mjdv_err = 0; }
        else { mjdv_err = h; mjdv_tx_bad++; tx_res = -1; }   /* refused: dropped, the table asks again */
        txq_len = 0;
    }
}

int mj_dvport_err(void) { return mjdv_err; }

void mj_dvport_link(mjn_link *l)
{
    l->send = dv_send;
    l->recv = dv_recv;
    l->now_ms = dv_now;
    l->air_busy = dv_busy;
    l->tx_result = dv_result;
    l->ctx = 0;
}

int mj_dvport_ready(void) { return 1; }
