/* FT8 QSO, both as the station calling CQ and as the one answering a CQ,
 * MIT.
 * Calling CQ: we transmit in even slots (second 0/30) and listen in odd ones.
 * After each odd slot's decode:
 *   CQ:     replies to us ("MYCALL HIS GRID" or "MYCALL HIS -NN") -> pick one
 *           (the user's pick if any, else a new station, then the strongest),
 *           send "HIS MYCALL -NN" -> REPORT. No reply -> CQ again.
 *   REPORT: "MYCALL HIS R-NN" -> send "HIS MYCALL RR73", log it -> RR73.
 *           Nothing new from him -> repeat the report, at most `retries`
 *           times, then give up -> CQ.
 *   RR73:   he repeats R-NN -> RR73 once more; otherwise -> CQ.
 * Answering a CQ (the user picks a "CQ ..." line): we transmit in the slots
 * of the other parity than his. After each of his slots:
 *   CALL:   "MYCALL HIS -NN" -> send "HIS MYCALL R-NN" -> R-REPORT.
 *           Nothing -> call again, at most `retries` times, then stop.
 *   R-REPORT: "MYCALL HIS RR73" (or RRR, 73) -> send "HIS MYCALL 73", log it,
 *           stop. He repeats -NN -> R-NN again. Nothing -> repeat, at most
 *           `retries` times, then stop.
 * More than `max_tx` transmissions in a row stop everything (no forgotten
 * transmitter). Only the worker thread runs this; the UI sets requests. */
#include <stdint.h>
#include <string.h>
#include "ic705.h"
#include "ft8/message.h"
#include "ft8_shared.h"

enum { Q_OFF, Q_CQ, Q_REPORT, Q_RR73, Q_CALL, Q_RREPORT };
static const char *const state_name[] = { "IDLE", "CQ", "REPORT", "RR73", "CALL", "R-REPORT" };

static uint32_t state, tries, txcount, rr73_again;
static uint32_t my_parity;                 /* the slots we transmit in: 0 = second 0/30, 1 = 15/45 */
/* a CQ the user chose to answer (set by the UI, taken by the worker) */
static volatile uint32_t req_call;
static struct { char call[12], grid[5]; uint32_t parity, hz; int snr; } call_req;
static char his[12], his_rpt[4];
static struct ft8_log_entry entry;         /* the QSO being made */
static volatile uint32_t req_cq, req_stop;
static char picked[12];
static volatile uint32_t pick_valid;
#define NWORKED 64
static char worked[NWORKED][12];
static uint32_t nworked;

static int split(const char *text, char tok[4][14])
{
    int n = 0;
    const char *p = text;
    while (*p && n < 4) {
        while (*p == ' ') p++;
        if (!*p) break;
        int k = 0;
        while (*p && *p != ' ' && k < 13) {            /* <CALL> (a hashed call we know): drop the brackets */
            if (*p != '<' && *p != '>')
                tok[n][k++] = *p;
            p++;
        }
        tok[n][k] = 0;
        while (*p && *p != ' ') p++;
        n++;
    }
    return n;
}

static int is_grid(const char *t)
{
    return strlen(t) == 4 && t[0] >= 'A' && t[0] <= 'R' && t[1] >= 'A' && t[1] <= 'R'
        && t[2] >= '0' && t[2] <= '9' && t[3] >= '0' && t[3] <= '9';
}

static int is_report(const char *t)          /* -NN or +NN */
{
    return (t[0] == '-' || t[0] == '+') && t[1] >= '0' && t[1] <= '9' && t[2] >= '0' && t[2] <= '9' && !t[3];
}

void ft8_qso_worked_add(const char *call)
{
    for (uint32_t i = 0; i < nworked; i++)
        if (!strcmp(worked[i], call))
            return;
    if (nworked < NWORKED) {
        strncpy(worked[nworked], call, sizeof worked[0] - 1);
        worked[nworked][sizeof worked[0] - 1] = 0;
        nworked++;
    }
}

static int is_worked(const char *call)
{
    for (uint32_t i = 0; i < nworked; i++)
        if (!strcmp(worked[i], call))
            return 1;
    return 0;
}

static void fmt_report(char *out, int snr)
{
    if (snr > 49) snr = 49;
    if (snr < -30) snr = -30;
    out[0] = snr < 0 ? '-' : '+';
    int a = snr < 0 ? -snr : snr;
    out[1] = (char)('0' + a / 10);
    out[2] = (char)('0' + a % 10);
    out[3] = 0;
}

static void send(const char *a, const char *b, const char *c)
{
    char msg[40];
    char *p = stpcpy(msg, a);
    *p++ = ' ';
    p = stpcpy(p, b);
    if (c && *c) {
        *p++ = ' ';
        stpcpy(p, c);
    }
    ft8_tx_queue(msg, my_parity);
}

static void send_cq(void)
{
    send("CQ", ft8_cfg.mycall, ft8_cfg.mygrid);
}

static void go(uint32_t s)
{
    state = s;
    tries = 0;
    ft8_ui_dirty();
}

/* a transmission has started (tx.c) */
void ft8_qso_sent(void)
{
    if (++txcount > (uint32_t)ft8_cfg.max_tx) {
        ic_log("ft8.tx_limit");
        req_stop = 1;
    }
}

void ft8_qso_stop(void)
{
    req_stop = 1;
}

void ft8_qso_cq(int on)
{
    if (on)
        req_cq = 1;
    else
        req_stop = 1;
}

/* the UI: answer the CQ of `call` heard in a slot of `parity` */
void ft8_qso_call(const char *call, const char *grid, uint32_t parity, int snr, uint32_t hz)
{
    if (req_call)
        return;
    strncpy(call_req.call, call, sizeof call_req.call - 1);
    call_req.call[sizeof call_req.call - 1] = 0;
    strncpy(call_req.grid, grid, sizeof call_req.grid - 1);
    call_req.grid[sizeof call_req.grid - 1] = 0;
    call_req.parity = parity & 1u;
    call_req.snr = snr;
    call_req.hz = hz;
    req_call = 1;
}

int ft8_qso_running(void)
{
    return state != Q_OFF;
}

/* the user picked a station that called us (UI) */
void ft8_qso_pick(const char *call)
{
    strncpy(picked, call, sizeof picked - 1);
    picked[sizeof picked - 1] = 0;
    pick_valid = 1;
}

void ft8_qso_status(char *out)
{
    char *p = stpcpy(out, state_name[state]);
    if (state == Q_REPORT || state == Q_RR73 || state == Q_CALL || state == Q_RREPORT) {
        *p++ = ' ';
        p = stpcpy(p, his);
    }
    if (state != Q_OFF) {
        p = stpcpy(p, "  TX ");
        *p++ = (char)('0' + txcount / 10u % 10u);
        *p++ = (char)('0' + txcount % 10u);
        *p++ = '/';
        *p++ = (char)('0' + ft8_cfg.max_tx / 10 % 10);
        *p++ = (char)('0' + ft8_cfg.max_tx % 10);
        *p = 0;
    }
}

/* worker start: put our own call into the callsign hash table, so that
 * messages to a non-standard call (sent hashed, e.g. "<JA9TEST> ...") decode
 * with the call instead of "<...>" */
void ft8_qso_init(void)
{
    if (!ft8_cfg.mycall[0])
        return;
    ftx_message_t msg;
    ftx_message_init(&msg);
    char text[40];
    char *p = stpcpy(text, "CQ ");
    p = stpcpy(p, ft8_cfg.mycall);
    if (ft8_cfg.mygrid[0]) {
        *p++ = ' ';
        stpcpy(p, ft8_cfg.mygrid);
    }
    ftx_message_encode(&msg, (ftx_callsign_hash_interface_t *)ft8_hash_if(), text);
}

/* the worker's loop: requests from the UI */
void ft8_qso_poll(void)
{
    if (req_stop) {
        req_stop = 0;
        req_cq = 0;
        ft8_tx_release();                       /* drops the queue; [STOP TX] held queueing until here */
        go(Q_OFF);
        txcount = 0;
        return;
    }
    if (req_cq) {
        req_cq = 0;
        if (!IC_CFG_QSO || !ft8_cfg.mycall[0]) {
            ic_log("ft8.no_callsign");
            return;
        }
        txcount = 0;
        my_parity = 0;
        go(Q_CQ);
        send_cq();
    }
    if (req_call) {
        if (!IC_CFG_QSO || !ft8_cfg.mycall[0]) {
            req_call = 0;
            ic_log("ft8.no_callsign");
            return;
        }
        ft8_tx_unqueue();
        strcpy(his, call_req.call);
        fmt_report(his_rpt, call_req.snr);
        memset(&entry, 0, sizeof entry);
        strcpy(entry.call, his);
        strcpy(entry.grid, call_req.grid);
        strcpy(entry.sent, his_rpt);
        ic_clock(&entry.start);
        entry.dial_hz = ft8_tx_dial() ? ft8_tx_dial() : ic_frequency_hz();   /* ADIF FREQ: where we sent */
        entry.audio_hz = call_req.hz;
        entry.ft4 = (uint32_t)ft8_mode_ft4();
        my_parity = call_req.parity ^ 1u;
        req_call = 0;
        txcount = 0;
        go(Q_CALL);
        tries = 1;
        send(his, ft8_cfg.mycall, ft8_cfg.mygrid);
        ic_log("ft8.calling");
        ic_log(his);
    }
}

/* answering a CQ: what did he send us in his slot? */
static void answer_slot(const struct ft8_slot *s)
{
    char tok[4][14];
    int got_rpt = -1, got_end = 0;
    for (uint32_t i = 0; i < s->n; i++) {
        int n = split(s->d[i].text, tok);
        if (n != 3 || strcmp(tok[0], ft8_cfg.mycall) || strcmp(tok[1], his))
            continue;
        if (is_report(tok[2])) {
            got_rpt = (int)i;
        } else if (!strcmp(tok[2], "RR73") || !strcmp(tok[2], "RRR") || !strcmp(tok[2], "73")) {
            got_end = 1;
        }
    }
    if (got_end && state == Q_RREPORT) {
        send(his, ft8_cfg.mycall, "73");
        ft8_qso_worked_add(his);
        ic_log("ft8.qso_logged");
        ic_log(his);
        ft8_log_qso(&entry);
        go(Q_OFF);
        return;
    }
    if (got_rpt >= 0) {
        split(s->d[got_rpt].text, tok);
        strcpy(entry.rcvd, tok[2]);
        fmt_report(his_rpt, s->d[got_rpt].snr);   /* his signal now */
        strcpy(entry.sent, his_rpt);
        char r[5] = "R";
        strcpy(r + 1, his_rpt);
        if (state == Q_CALL) {
            go(Q_RREPORT);
            tries = 1;
        } else if (++tries > (uint32_t)ft8_cfg.retries) {
            ic_log("ft8.qso_gave_up");
            go(Q_OFF);
            return;
        }
        send(his, ft8_cfg.mycall, r);
        return;
    }
    if (++tries > (uint32_t)ft8_cfg.retries) {
        ic_log("ft8.qso_gave_up");
        go(Q_OFF);
        return;
    }
    if (state == Q_CALL) {
        send(his, ft8_cfg.mycall, ft8_cfg.mygrid);
    } else {
        char r[5] = "R";
        strcpy(r + 1, entry.sent);
        send(his, ft8_cfg.mycall, r);
    }
}

/* the worker, after every decoded slot */
void ft8_qso_slot(const struct ft8_slot *s)
{
    uint32_t parity = s->parity;
    if (!IC_CFG_QSO) {
        if (IC_CFG_TX_TEST && parity == 1u)
            ft8_tx_queue("CFW TX TEST", 0);
        return;
    }
    if (parity == my_parity || state == Q_OFF)  /* our own transmit slot, or idle */
        return;
    if (state == Q_CALL || state == Q_RREPORT) {
        answer_slot(s);
        return;
    }
    char tok[4][14];
    if (state == Q_CQ) {
        int best = -1, best_new = 0, best_snr = -99;
        for (uint32_t i = 0; i < s->n; i++) {
            int n = split(s->d[i].text, tok);
            if (n != 3 || strcmp(tok[0], ft8_cfg.mycall) || !(is_grid(tok[2]) || is_report(tok[2])))
                continue;
            if (pick_valid && !strcmp(tok[1], picked)) {
                best = (int)i;
                break;
            }
            int nw = !is_worked(tok[1]);
            if (best < 0 || nw > best_new || (nw == best_new && s->d[i].snr > best_snr)) {
                best = (int)i; best_new = nw; best_snr = s->d[i].snr;
            }
        }
        pick_valid = 0;
        if (best < 0) {
            send_cq();
            return;
        }
        split(s->d[best].text, tok);
        strncpy(his, tok[1], sizeof his - 1);
        fmt_report(his_rpt, s->d[best].snr);
        memset(&entry, 0, sizeof entry);
        strcpy(entry.call, his);
        if (is_grid(tok[2]))
            strcpy(entry.grid, tok[2]);
        else
            strcpy(entry.rcvd, tok[2]);          /* he answered with a report already */
        strcpy(entry.sent, his_rpt);
        ic_clock(&entry.start);
        entry.dial_hz = ft8_tx_dial() ? ft8_tx_dial() : ic_frequency_hz();   /* ADIF FREQ: where we sent */
        entry.audio_hz = s->d[best].hz;
        entry.ft4 = s->ft4;
        go(Q_REPORT);
        tries = 1;
        send(his, ft8_cfg.mycall, his_rpt);
        return;
    }
    /* REPORT or RR73: what did he send us? */
    int got_r = 0, heard = 0;
    for (uint32_t i = 0; i < s->n; i++) {
        int n = split(s->d[i].text, tok);
        if (n < 2 || strcmp(tok[0], ft8_cfg.mycall) || strcmp(tok[1], his))
            continue;
        heard = 1;
        if (n == 3 && tok[2][0] == 'R' && is_report(tok[2] + 1)) {
            got_r = 1;
            strcpy(entry.rcvd, tok[2] + 1);
        }
    }
    if (state == Q_REPORT) {
        if (got_r) {
            send(his, ft8_cfg.mycall, "RR73");
            ft8_qso_worked_add(his);
            ic_log("ft8.qso_logged");
            ic_log(his);
            ft8_log_qso(&entry);                 /* after queueing: the card may be slow */
            rr73_again = 0;
            go(Q_RR73);
            return;
        }
        (void)heard;
        if (++tries > (uint32_t)ft8_cfg.retries) {
            ic_log("ft8.qso_gave_up");
            go(Q_CQ);
            send_cq();
            return;
        }
        send(his, ft8_cfg.mycall, his_rpt);
        return;
    }
    /* Q_RR73 */
    if (got_r && !rr73_again) {
        rr73_again = 1;
        send(his, ft8_cfg.mycall, "RR73");
        return;
    }
    go(Q_CQ);
    send_cq();
}
