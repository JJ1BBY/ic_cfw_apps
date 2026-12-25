/* SPDX-License-Identifier: MIT */
/* The table over the air: mj_net.h
 *
 * Every station keeps the same record: a numbered list of messages (seq 0, 1, 2 ...). Who sends
 * the next one follows from the game itself, so every station knows whom it waits for:
 *   seq 0 table (host), 1..4 promise, 5..8 open (in table order), then per hand:
 *   hand start (dealer), then turn actions; after a discard (riichi, added kan) an answer from
 *   each other seat (right, across, left); at the end the final scores from each seat.
 * A seat the CPU plays (the station fell silent) sends nothing: every station computes its moves.
 * Lines: "MJ" ver table(2) who seq(3) type body chain(4) crc(4), characters 0-9 A-Z only.
 * Version 2: a call sign on the air is followed by its station's tag (3 characters, 15 bits), and a
 * station is known by both, so two stations with the same call sign can sit at one table. */
#include <string.h>   /* memcpy, memset */
#include "mj_net.h"
#include "mj_chat.h"

/* the module has memcpy and memset only (like the engine): the rest here */
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static int same(const void *a, const void *b, int n)
{
    const uint8_t *x = a, *y = b;
    while (n-- > 0) if (*x++ != *y++) return 0;
    return 1;
}
static void move_down(void *d, const void *s, int n)   /* d below s */
{
    uint8_t *x = d;
    const uint8_t *y = s;
    while (n-- > 0) *x++ = *y++;
}

/* time limits, ms that count (the clock stands still while the air is busy) */
#define ASK_TURN 60000u
#define ASK_CALL 10000u
#define WAIT_ACT 65000u
#define WAIT_SHORT 12000u
#define WAIT_AUTO 3000u
#define Q_AFTER 2000u
#define NUDGE_GAP 10000u
#define SUBST_AFTER 30000u
#define Q_GAP 4000u
#define ALT_DELAY 5000u
#define RESYNC_AFTER 90000u
#define RECRUIT_GAP 10000u
#define BACK_GAP 20000u
#define SUSPECT_MAX 30000u
#define SUSPECT_DEPTH 6
#define HOLD_MAX 8000u
#define REQ_AGAIN 60000u

enum { P_START, P_ACT, P_RESP, P_END };

static const char B32[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

static int b32v(char c)
{
    int i;
    for (i = 0; i < 32; i++) if (B32[i] == c) return i;
    return -1;
}

static void put_bits(char *o, uint32_t v, int nch)
{
    int i;
    for (i = nch - 1; i >= 0; i--) { o[i] = B32[v & 31]; v >>= 5; }
}

static int get_bits(const char *s, int nch, uint32_t *v)
{
    uint32_t x = 0;
    int i, d;
    for (i = 0; i < nch; i++) {
        if ((d = b32v(s[i])) < 0) return -1;
        x = x << 5 | (uint32_t)d;
    }
    *v = x;
    return 0;
}

#define NCH(nbytes) (((nbytes) * 8 + 4) / 5)

static void put_bytes(char *o, const uint8_t *b, int nb)
{
    int nbits = nb * 8, i, k;
    for (i = 0; i < NCH(nb); i++) {
        int v = 0;
        for (k = 0; k < 5; k++) {
            int bit = i * 5 + k;
            v = v << 1 | (bit < nbits ? (b[bit >> 3] >> (7 - (bit & 7))) & 1 : 0);
        }
        o[i] = B32[v];
    }
}

static int get_bytes(const char *s, int nb, uint8_t *b)
{
    int nbits = nb * 8, i, k, d;
    memset(b, 0, (unsigned)nb);
    for (i = 0; i < NCH(nb); i++) {
        if ((d = b32v(s[i])) < 0) return -1;
        for (k = 0; k < 5; k++) {
            int bit = i * 5 + k;
            if (bit < nbits && (d >> (4 - k) & 1)) b[bit >> 3] |= (uint8_t)(0x80 >> (bit & 7));
        }
    }
    return 0;
}

static uint16_t crc16(const char *s, int n)
{
    uint16_t c = 0xFFFF;
    int i, k;
    for (i = 0; i < n; i++) {
        c ^= (uint16_t)((uint8_t)s[i] << 8);
        for (k = 0; k < 8; k++) c = (uint16_t)(c & 0x8000 ? (c << 1) ^ 0x1021 : c << 1);
    }
    return c;
}

static uint32_t top20(const uint8_t h[32]) { return (uint32_t)h[0] << 12 | (uint32_t)h[1] << 4 | h[2] >> 4; }

static void chain_next(const uint8_t prev[32], const char *line, int n, uint8_t out[32])
{
    uint8_t buf[32 + MJN_MAXLINE];
    memcpy(buf, prev, 32);
    memcpy(buf + 32, line, (unsigned)n);
    mj_sha256(buf, (uint32_t)(32 + n), out);
}

/* ---- rules ---- */
static void put16(uint8_t *o, int32_t v) { o[0] = (uint8_t)((uint32_t)v >> 8); o[1] = (uint8_t)v; }
static int32_t get16s(const uint8_t *i) { return (int16_t)(uint16_t)(i[0] << 8 | i[1]); }

void mjn_rules_pack(const mj_rules *r, uint8_t o[29])
{
    int i;
    o[0] = r->east_only; o[1] = r->red[0]; o[2] = r->red[1]; o[3] = r->red[2];
    o[4] = r->kuitan; o[5] = r->atozuke; o[6] = r->kiriage; o[7] = r->kazoe;
    o[8] = r->double_yakuman; o[9] = r->yakuman_stack; o[10] = r->head_bump;
    o[11] = r->triple_ron_draw; o[12] = r->bust_end; o[13] = r->double_wind_fu;
    o[14] = r->renchan_tenpai; o[15] = r->sticks_to_top; o[16] = r->agari_yame;
    put16(o + 17, r->start_points / 100);
    put16(o + 19, r->return_points / 100);
    for (i = 0; i < 4; i++) put16(o + 21 + 2 * i, r->uma[i] / 100);
}

int mjn_rules_unpack(const uint8_t in[29], mj_rules *r)
{
    int i;
    memset(r, 0, sizeof *r);
    r->east_only = in[0]; r->red[0] = in[1]; r->red[1] = in[2]; r->red[2] = in[3];
    r->kuitan = in[4]; r->atozuke = in[5]; r->kiriage = in[6]; r->kazoe = in[7];
    r->double_yakuman = in[8]; r->yakuman_stack = in[9]; r->head_bump = in[10];
    r->triple_ron_draw = in[11]; r->bust_end = in[12]; r->double_wind_fu = in[13];
    r->renchan_tenpai = in[14]; r->sticks_to_top = in[15]; r->agari_yame = in[16];
    r->start_points = get16s(in + 17) * 100;
    r->return_points = get16s(in + 19) * 100;
    for (i = 0; i < 4; i++) r->uma[i] = get16s(in + 21 + 2 * i) * 100;
    return r->red[0] <= 4 && r->red[1] <= 4 && r->red[2] <= 4 && r->atozuke <= 4 ? 0 : -1;
}

static uint32_t rules_hash(const mj_rules *r)
{
    uint8_t p[29], h[32];
    mjn_rules_pack(r, p);
    mj_sha256(p, 29, h);
    return top20(h);
}

/* ---- small helpers ---- */
static void emit(mjn *n, int ev, int seat, const mj_action *a, const uint8_t *d)
{
    if (n->event) n->event(n->event_ctx, ev, seat, a, d);
}

static uint32_t jitter(mjn *n, uint32_t lo, uint32_t hi)
{
    uint32_t x = n->rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    n->rng = x;
    return lo + x % (hi - lo + 1);
}

static uint32_t rh20(const mjn *n)
{
    return (uint32_t)n->rules_hash[0] << 12 | (uint32_t)n->rules_hash[1] << 4 | n->rules_hash[2] >> 4;
}

/* a station on the air: length, call sign, tag (3 characters) */
static int put_call(char *o, const char *c, uint16_t tag)
{
    int l = (int)slen(c);
    o[0] = B32[l];
    memcpy(o + 1, c, (unsigned)l);
    put_bits(o + 1 + l, tag & MJN_TAG, 3);
    return l + 4;
}

static int get_call(const char *s, int avail, char out[MJN_CALL + 1], uint16_t *tag)
{
    int l = b32v(s[0]), i;
    uint32_t t;
    if (l < 1 || l > MJN_CALL || l + 4 > avail) return -1;
    for (i = 0; i < l; i++) {
        char c = s[1 + i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'))) return -1;
        out[i] = c;
    }
    out[l] = 0;
    if (get_bits(s + 1 + l, 3, &t) || !t || t > MJN_TAG) return -1;
    *tag = (uint16_t)t;
    return l + 4;
}

/* the same station: call sign and tag */
static int same_station(const char *a, uint16_t ta, const char *b, uint16_t tb)
{
    return ta == tb && slen(a) == slen(b) && same(a, b, slen(a));
}

static void put_score(char *o, int32_t s)
{
    int32_t v = s / 100 + 16384;
    if (v < 0) v = 0;
    if (v > 32767) v = 32767;
    put_bits(o, (uint32_t)v, 3);
}

/* ---- the ring of sent and received record lines (for resending) ---- */
static void ring_add(mjn *n, uint16_t seq, int mine, const char *l, int len)
{
    int need = 4 + len;
    while (n->ring_used + need > MJN_RING && n->ring_used) {
        int first = 4 + n->ring[3];
        move_down(n->ring, n->ring + first, n->ring_used - first);
        n->ring_used = (uint16_t)(n->ring_used - first);
    }
    n->ring[n->ring_used] = (uint8_t)seq;
    n->ring[n->ring_used + 1] = (uint8_t)(seq >> 8);
    n->ring[n->ring_used + 2] = (uint8_t)mine;
    n->ring[n->ring_used + 3] = (uint8_t)len;
    memcpy(n->ring + n->ring_used + 4, l, (unsigned)len);
    n->ring_used = (uint16_t)(n->ring_used + need);
}

static const uint8_t *ring_find(const mjn *n, uint16_t seq)
{
    int i = 0;
    while (i < n->ring_used) {
        if ((n->ring[i] | n->ring[i + 1] << 8) == seq) return n->ring + i;
        i += 4 + n->ring[i + 3];
    }
    return 0;
}

static int ring_mine(const mjn *n, uint16_t seq)
{
    const uint8_t *e = ring_find(n, seq);
    return e && e[2];
}

static void queue_seq(mjn *n, uint16_t seq)
{
    int i;
    if (n->role == MJN_WATCH || !ring_find(n, seq)) return;
    for (i = 0; i < n->nout; i++) if (n->outq[i] == seq) return;
    if (n->nout < 8) n->outq[n->nout++] = seq;
}

/* control lines: no record number of their own, no chain */
static void send_ctrl(mjn *n, int who, uint16_t seq, char type, const char *body, int blen)
{
    char o[48];
    int p, i;
    if (n->role == MJN_WATCH) return;
    o[0] = 'M'; o[1] = 'J'; o[2] = B32[MJN_VERSION];
    put_bits(o + 3, n->table, 2);
    o[5] = (char)('0' + (who & 3));
    put_bits(o + 6, seq, 3);
    o[9] = type;
    memcpy(o + 10, body, (unsigned)blen);
    p = 10 + blen;
    memcpy(o + p, "0000", 4);
    put_bits(o + p + 4, crc16(o, p + 4), 4);
    p += 8;
    for (i = 0; i < MJN_CTRL; i++)
        if (n->ctrl_len[i] == p && same(n->ctrl[i], o, (unsigned)p)) return;
    for (i = 0; i < MJN_CTRL; i++) if (!n->ctrl_len[i]) break;
    if (i == MJN_CTRL) i = MJN_CTRL - 1;  /* replace the newest */
    memcpy(n->ctrl[i], o, (unsigned)p);
    n->ctrl_len[i] = (uint8_t)p;
}

/* one transmission: a line of the table, and after it (CR between) the chat line that waits */
static int air_send(mjn *n, const char *l, int len)
{
    char b[MJN_MAXLINE];
    int k = n->chat ? mjc_line(n->chat, n, b + len + 1, MJN_MAXLINE - len - 1) : 0;
    if (!k) return n->link.send(n->link.ctx, l, len, 2);
    memcpy(b, l, (unsigned)len);
    b[len] = '\r';
    if (n->link.send(n->link.ctx, b, len + 1 + k, 2)) return 1;
    mjc_gone(n->chat);
    return 0;
}

static void flush(mjn *n)
{
    int i;
    if (n->role == MJN_WATCH) return;
    for (i = 0; i < MJN_CTRL; i++)
        if (n->ctrl_len[i]) {
            if (air_send(n, n->ctrl[i], n->ctrl_len[i])) return;
            n->n_tx++;
            n->ctrl_len[i] = 0;
            return;   /* one transmission per poll */
        }
    while (n->nout) {
        const uint8_t *e = ring_find(n, n->outq[0]);
        if (e) {
            if (air_send(n, (const char *)e + 4, e[3])) return;
            n->n_tx++;
        }
        move_down(n->outq, n->outq + 1, (int)((n->nout - 1) * sizeof n->outq[0]));
        n->nout--;
        if (e) return;
    }
}

/* ---- who comes next ---- */
static int first_present(const mjn *n, int from)
{
    int i;
    for (i = 0; i < 4; i++) if (!(n->subst >> ((from + i) & 3) & 1)) return (from + i) & 3;
    return from & 3;
}

/* the sender of the next record line (call index during setup, seat later), -1 none */
static int expect(const mjn *n, char *type)
{
    if (n->state == MJN_S_SETUP) {
        int c = n->ncall;   /* the stations at the table (1..4; the CPU plays the other seats) */
        if (n->next == 0) { *type = 'C'; return 0; }
        if (n->next <= c) { *type = 'P'; return n->next - 1; }
        if (n->next <= 2 * c) { *type = 'O'; return n->next - 1 - c; }
        return -1;
    }
    if (n->state != MJN_S_PLAY || !n->g) return -1;
    switch (n->pst) {
    case P_START: *type = 'S'; return first_present(n, n->g->dealer);
    case P_ACT: *type = 'A'; return n->g->turn;
    case P_RESP: *type = 'Y'; return n->resp_seat[n->resp_i];
    case P_END: *type = 'E'; return n->end_i;
    }
    return -1;
}

static int my_who(const mjn *n) { return n->state == MJN_S_SETUP ? n->me : n->seat; }

static int nudger_of(const mjn *n, int s)
{
    int i;
    if (n->state == MJN_S_SETUP) return n->ncall > 1 ? (s + 1) % n->ncall : -1;
    for (i = 1; i < 4; i++) if (!(n->subst >> ((s + i) & 3) & 1)) return (s + i) & 3;
    return -1;
}

static void restart_wait(mjn *n)
{
    n->wait_since = n->clk;
    n->resent = n->nudged = 0;
    n->asking = 0;
}

/* why 'L': the whole table stops (a second station fell silent, or one before the game began).
 * Any other reason: my record differs from the others (the plan: this station stops; the CPU
 * plays its seat to the end, the others are told with X and take the seat at its next turn) */
static void do_abort(mjn *n, char why)
{
    char b = why;
    if (n->state == MJN_S_ABORT || n->state == MJN_S_OUT) return;
    if (why != 'L' && n->state == MJN_S_PLAY && n->role != MJN_WATCH) {
        send_ctrl(n, my_who(n), n->next, 'X', &b, 1);
        n->state = MJN_S_OUT;
        n->n_lost++;
        emit(n, MJN_E_OUT, why, 0, 0);
        return;
    }
    send_ctrl(n, my_who(n), n->next, 'X', &b, 1);
    n->state = MJN_S_ABORT;
    emit(n, MJN_E_ABORT, why, 0, 0);
}

/* ---- the hand ---- */
void mjn_digest_game(const mj_game *g, uint8_t out[32])
{
    uint8_t buf[2 + 4 * (1 + MJ_RIVER + 1 + 8)];
    int p, i, k = 0, hn = g->hand_count ? g->hand_count - 1 : 0;
    buf[k++] = (uint8_t)hn; buf[k++] = (uint8_t)(hn >> 8);
    for (p = 0; p < 4; p++) {
        buf[k++] = g->nriver[p];
        for (i = 0; i < g->nriver[p]; i++) buf[k++] = g->river[p][i];
        buf[k++] = g->nmeld[p];
        for (i = 0; i < g->nmeld[p]; i++) { buf[k++] = g->meld[p][i].type; buf[k++] = MJ_KIND(g->meld[p][i].tiles[0]); }
    }
    mj_sha256(buf, (uint32_t)k, out);
}

static void digest_light(const mjn *n, uint8_t out[32])
{
    const mjn_light *L = &n->light;
    uint8_t buf[2 + 4 * (1 + MJ_RIVER + 1 + 8)];
    int p, i, k = 0;
    buf[k++] = (uint8_t)n->hand_no; buf[k++] = (uint8_t)(n->hand_no >> 8);
    for (p = 0; p < 4; p++) {
        buf[k++] = L->nriver[p];
        for (i = 0; i < L->nriver[p]; i++) buf[k++] = L->river[p][i];
        buf[k++] = L->nmeld[p];
        for (i = 0; i < L->nmeld[p]; i++) { buf[k++] = L->meld[p][i].type; buf[k++] = L->meld[p][i].kind; }
    }
    mj_sha256(buf, (uint32_t)k, out);
}

static void start_resp(mjn *n, int d);

static void hand_over(mjn *n)
{
    uint8_t d[32];
    mjn_digest_game(n->g, d);
    emit(n, MJN_E_HAND_END, -1, 0, d);
    mj_next_hand(n->g);
    if (n->g->phase == MJ_PH_GAME_OVER) {
        n->pst = P_END;
        n->end_i = (uint8_t)first_present(n, 0);   /* seats from 0 upward, the CPU's left out */
    } else n->pst = P_START;
}

static void after_move(mjn *n)
{
    if (n->g->phase == MJ_PH_HAND_OVER) hand_over(n);
    else if (n->pst == P_RESP) ;
    else n->pst = P_ACT;
}

static void start_resp(mjn *n, int d)
{
    int i;
    n->resp_d = (uint8_t)d;
    n->nresp = 0;
    n->resp_i = 0;
    for (i = 1; i < 4; i++) {
        int s = (d + i) & 3;
        if ((n->opts & MJN_O_CALLERS_ONLY) &&
            !(n->g->phase == MJ_PH_CALL && (n->g->need >> s & 1))) continue;
        n->resp_seat[n->nresp++] = (uint8_t)s;
    }
    if (n->nresp) n->pst = P_RESP;
    else { n->pst = P_ACT; after_move(n); }
}

/* a move of `seat` (type 'A' turn, 'Y' answer); 0 ok, -1 not legal (the records differ) */
static int apply_move(mjn *n, int seat, char type, const mj_action *a)
{
    mj_game *g = n->g;
    if (type == 'A') {
        if (n->pst != P_ACT || g->phase != MJ_PH_TURN || g->turn != seat) return -1;
        if (mj_submit(g, seat, a)) return -1;
        emit(n, MJN_E_ACTION, seat, a, 0);
        if (g->phase == MJ_PH_HAND_OVER) { hand_over(n); return 0; }
        if (a->type == MJ_A_DISCARD || a->type == MJ_A_RIICHI || a->type == MJ_A_KAKAN) start_resp(n, seat);
        else n->pst = P_ACT;
        return 0;
    }
    if (n->pst != P_RESP || n->resp_seat[n->resp_i] != seat) return -1;
    if (g->phase == MJ_PH_CALL && (g->need >> seat & 1) && !(g->got >> seat & 1)) {
        if (mj_submit(g, seat, a)) return -1;
    } else if (a->type != MJ_A_PASS) return -1;
    emit(n, MJN_E_ACTION, seat, a, 0);
    if (++n->resp_i >= n->nresp) {
        if (g->phase == MJ_PH_CALL) return -1;   /* someone who could call did not answer */
        n->pst = P_ACT;
        after_move(n);
    }
    return 0;
}

/* the choices of `seat` for the line awaited (turn 'A' or answer 'Y'): an answer has choices
 * only while the game waits for calls; after a discard nobody can call, the game has already
 * gone on to the next turn, and the answer is "no" (an acknowledgement) */
static int legal_for(const mjn *n, int seat, char type, mj_action *acts, int max)
{
    int k;
    if ((type == 'Y') != (n->g->phase == MJ_PH_CALL)) return 0;
    if (type == 'Y' && (n->g->got >> seat & 1)) return 0;
    k = mj_legal(n->g, seat, acts, max);
    return k > max ? max : k;
}

/* the CPU's move for a seat it plays (every station computes the same) */
static int cpu_move(mjn *n, int seat, char type, mj_action *out)
{
    mj_action acts[64];
    mj_view v;
    int k = legal_for(n, seat, type, acts, 64);
    if (type == 'Y' && !k) { memset(out, 0, sizeof *out); out->type = MJ_A_PASS; return 0; }
    if (!k) return -1;
    mj_get_view(n->g, seat, &v);
    *out = acts[mj_cpu_choose(&v, acts, k)];
    return 0;
}

/* ---- record lines ---- */
typedef struct {
    const char *l;
    int len, who, blen;
    uint16_t seq;
    char type;
    const char *body;
    uint32_t chain;
} line_t;

static int parse(const char *l, int len, line_t *o, uint16_t *table)
{
    uint32_t v, c;
    int i;
    if (len < 18 || len > MJN_MAXLINE || l[0] != 'M' || l[1] != 'J') return -1;
    for (i = 0; i < len; i++)
        if (!((l[i] >= '0' && l[i] <= '9') || (l[i] >= 'A' && l[i] <= 'Z'))) return -1;
    if (get_bits(l + len - 4, 4, &c) || c != crc16(l, len - 4)) return -2;
    if (b32v(l[2]) != MJN_VERSION) return -1;
    if (get_bits(l + 3, 2, &v)) return -1;
    *table = (uint16_t)v;
    if (l[5] < '0' || l[5] > '3') return -1;
    o->who = l[5] - '0';
    if (get_bits(l + 6, 3, &v)) return -1;
    o->seq = (uint16_t)v;
    o->type = l[9];
    o->body = l + 10;
    o->blen = len - 18;
    if (get_bits(l + len - 8, 4, &o->chain)) return -1;
    o->l = l;
    o->len = len;
    return 0;
}

static int act_body(char *o, const mj_action *a)
{
    o[0] = B32[a->type & 31];
    put_bits(o + 1, a->tile, 2);
    put_bits(o + 3, a->t1, 2);
    put_bits(o + 5, a->t2, 2);
    return 7;
}

static int get_act(const char *b, int blen, mj_action *a)
{
    uint32_t t, x, y;
    int ty;
    if (blen != 7 || (ty = b32v(b[0])) < 0 || ty > MJ_A_MINKAN) return -1;
    if (get_bits(b + 1, 2, &t) || get_bits(b + 3, 2, &x) || get_bits(b + 5, 2, &y)) return -1;
    if (t > 255 || x > 255 || y > 255) return -1;
    a->type = (uint8_t)ty; a->tile = (uint8_t)t; a->t1 = (uint8_t)x; a->t2 = (uint8_t)y;
    return 0;
}

/* the body of a hand start, from the game as dealt (subst: the seats the CPU plays from here) */
static int start_body(const mjn *n, char *o, int subst)
{
    const mj_game *g = n->g;
    int k = 0, i;
    o[k++] = B32[n->opts & 31];
    put_bits(o + k, (uint32_t)(g->hand_count - 1) & 1023, 2); k += 2;
    o[k++] = B32[g->round_wind & 31];
    o[k++] = B32[g->kyoku & 31];
    o[k++] = B32[g->dealer & 3];
    put_bits(o + k, g->honba, 2); k += 2;
    put_bits(o + k, g->sticks, 2); k += 2;
    for (i = 0; i < 4; i++) { put_score(o + k, g->score[i]); k += 3; }
    o[k++] = B32[subst & 15];
    if (n->opts & MJN_O_WATCH_HANDS) {
        uint8_t sb[16], rp[29];
        for (i = 0; i < 4; i++) {
            sb[4 * i] = (uint8_t)g->seeds[i]; sb[4 * i + 1] = (uint8_t)(g->seeds[i] >> 8);
            sb[4 * i + 2] = (uint8_t)(g->seeds[i] >> 16); sb[4 * i + 3] = (uint8_t)(g->seeds[i] >> 24);
        }
        put_bytes(o + k, sb, 16); k += NCH(16);
        mjn_rules_pack(&g->rules, rp);
        put_bytes(o + k, rp, 29); k += NCH(29);
    }
    return k;
}
#define START_FIXED 23

static int end_body(const mjn *n, char *o)
{
    int i;
    for (i = 0; i < 4; i++) put_score(o + 3 * i, n->g->score[i]);
    return 12;
}

static void finish_setup(mjn *n);
static int accept(mjn *n, const line_t *L, int own);

/* build a record line of mine, take it into the record and queue it */
static void send_log(mjn *n, char type, const char *body, int blen)
{
    char o[MJN_MAXLINE];
    uint8_t h[32], zero[32];
    line_t L;
    uint16_t t;
    int p;
    o[0] = 'M'; o[1] = 'J'; o[2] = B32[MJN_VERSION];
    put_bits(o + 3, n->table, 2);
    o[5] = (char)('0' + my_who(n));
    if (type == 'D') o[5] = (char)('0' + nudger_of(n, b32v(body[0])));
    put_bits(o + 6, n->next, 3);
    o[9] = type;
    memcpy(o + 10, body, (unsigned)blen);
    p = 10 + blen;
    memset(zero, 0, 32);
    chain_next(type == 'S' ? zero : n->chain, o, p, h);
    put_bits(o + p, top20(h), 4);
    put_bits(o + p + 4, crc16(o, p + 4), 4);
    p += 8;
    if (parse(o, p, &L, &t) == 0 && accept(n, &L, 1) == 0) queue_seq(n, L.seq);
}

static void store_pending(mjn *n, const line_t *L)
{
    int i, slot = -1;
    for (i = 0; i < MJN_PEND; i++) {
        if (n->pend_len[i] && n->pend_seq[i] == L->seq) return;
        if (!n->pend_len[i] && slot < 0) slot = i;
    }
    if (L->type == 'S') {   /* keep the newest hand start: a station far behind starts again there */
        for (i = 0; i < MJN_PEND; i++)
            if (n->pend_len[i] && n->pend[i][9] == 'S') {
                if (n->pend_seq[i] > L->seq) return;
                slot = i;
            }
    }
    if (slot < 0) {   /* full: drop the farthest line that is not a hand start */
        int far = -1;
        for (i = 0; i < MJN_PEND; i++)
            if (n->pend[i][9] != 'S' && (far < 0 || n->pend_seq[i] > n->pend_seq[far])) far = i;
        if (far < 0 || (L->type != 'S' && L->seq > n->pend_seq[far])) return;
        slot = far;
    }
    memcpy(n->pend[slot], L->l, (unsigned)L->len);
    n->pend_len[slot] = (uint8_t)L->len;
    n->pend_seq[slot] = L->seq;
}

/* take line L (seq == next) into the record: 0 ok, -1 refused (stopped) */
static int accept(mjn *n, const line_t *L, int own)
{
    uint8_t h[32], zero[32];
    char et = 0;
    int es = expect(n, &et), watch = n->role == MJN_WATCH;
    mj_action a;
    memset(zero, 0, 32);
    /* the chain: restarts at every hand start, so an onlooker can check it from there */
    chain_next(L->type == 'S' ? zero : n->chain, L->l, L->len - 8, h);
    if ((n->chain_ok || L->type == 'S') && top20(h) != L->chain) {
        /* the line was made from another record than mine. Either its sender is out of step
         * (it took a line of its own that never reached us, out of range while the CPU took its
         * seat), or I am (I took such a line). Ask for the lines before this one to see which:
         * the line is not taken meanwhile; the table does not stop for it */
        n->n_chain_bad++;
        if (watch) { n->watching = 0; emit(n, MJN_E_WATCH_LOST, -1, 0, 0); return -1; }
        if (!own && !n->suspect_on && n->next > 0) {
            n->suspect_on = 1;
            n->suspect = (uint16_t)(n->next - 1);
            n->suspect_at = n->clk;
            send_ctrl(n, my_who(n), n->suspect, 'Q', "", 0);
        }
        return -1;
    }
    if (L->type == 'D' && n->state == MJN_S_PLAY) {
        int s = L->blen == 1 ? b32v(L->body[0]) : -1;
        if (s != es || L->who != nudger_of(n, s) || (n->subst & ~n->cpu)) goto bad;
    } else if (L->type != et || L->who != es) goto bad;
    switch (L->type) {
    case 'C': {
        uint32_t o, rh;
        int k = 5, i;
        char calls[4][MJN_CALL + 1];
        uint16_t tags[4] = {0, 0, 0, 0};
        if (L->blen < 5 || get_bits(L->body, 1, &o) || get_bits(L->body + 1, 4, &rh)) goto bad;
        memset(calls, 0, sizeof calls);
        for (i = 0; i < 4 && k < L->blen; i++) {   /* 1..4 stations */
            int c = get_call(L->body + k, L->blen - k, calls[i], &tags[i]);
            if (c < 0) goto bad;
            k += c;
        }
        if (k != L->blen || !i || rh != rh20(n)) goto bad;
        memcpy(n->call, calls, sizeof calls);
        memcpy(n->tag, tags, sizeof tags);
        memset(n->rands, 0, sizeof n->rands);
        n->ncall = (uint8_t)i;
        n->opts = (uint8_t)o;
        break;
    }
    case 'P':
        if (L->blen != NCH(16) || get_bytes(L->body, 16, n->commit[L->who])) goto bad;
        break;
    case 'O': {
        uint8_t buf[MJN_CALL + 16], hh[32];
        if (L->blen != NCH(16) || get_bytes(L->body, 16, n->rands[L->who])) goto bad;
        memset(buf, 0, MJN_CALL);
        memcpy(buf, n->call[L->who], slen(n->call[L->who]));
        memcpy(buf + MJN_CALL, n->rands[L->who], 16);
        mj_sha256(buf, sizeof buf, hh);
        if (!same(hh, n->commit[L->who], 16)) { do_abort(n, 'R'); return -1; }
        break;
    }
    case 'S': {
        char mine[MJN_MAXLINE];
        int k = start_body(n, mine, 0), ns;
        if (L->blen != k) goto bad;
        ns = b32v(L->body[START_FIXED - 1]);
        if (ns < 0 || (ns & ~n->subst)) goto bad;
        mine[START_FIXED - 1] = L->body[START_FIXED - 1];
        if (!same(mine, L->body, k)) goto bad;
        {
            int i, was = n->subst;
            n->subst = (uint8_t)ns;
            for (i = 0; i < 4; i++)
                if ((was >> i & 1) && !(ns >> i & 1)) {
                    emit(n, MJN_E_BACK, i, 0, 0);
                    n->n_back++;
                    n->back_heard &= (uint8_t)~(1 << i);
                    if (i == n->seat) n->back_pending = 0;
                }
        }
        n->pst = P_ACT;
        emit(n, MJN_E_HAND_START, n->g->dealer, 0, 0);
        break;
    }
    case 'A': case 'Y':
        if (get_act(L->body, L->blen, &a) || apply_move(n, L->who, L->type, &a)) goto bad;
        break;
    case 'D': {
        int s = b32v(L->body[0]);
        n->subst |= (uint8_t)(1 << s);
        n->back_heard &= (uint8_t)~(1 << s);
        n->n_subst++;
        emit(n, MJN_E_SUBST, s, 0, 0);
        if (s == n->seat) n->back_pending = 1;
        if (n->pst == P_END) {
            int i;
            for (i = n->end_i; i < 4 && (n->subst >> i & 1); i++) ;
            n->end_i = (uint8_t)i;
        }
        break;
    }
    case 'E': {
        char mine[12];
        int i;
        end_body(n, mine);
        if (L->blen != 12 || !same(mine, L->body, 12)) goto bad;
        for (i = n->end_i + 1; i < 4 && (n->subst >> i & 1); i++) ;
        n->end_i = (uint8_t)i;
        break;
    }
    default: goto bad;
    }
    memcpy(n->chain, h, 32);
    n->chain_ok = 1;
    ring_add(n, L->seq, own, L->l, L->len);
    n->next = (uint16_t)(L->seq + 1);
    restart_wait(n);
    if (L->type == 'O' && n->next == 1 + 2 * n->ncall) finish_setup(n);
    if ((L->type == 'E' || L->type == 'D') && n->pst == P_END && n->end_i >= 4) {
        n->state = MJN_S_OVER;
        emit(n, MJN_E_GAME_OVER, -1, 0, 0);
    }
    return 0;
bad:
    n->n_err++;
    if (watch) { n->watching = 0; emit(n, MJN_E_WATCH_LOST, -1, 0, 0); }
    else do_abort(n, 'E');
    return -1;
}

static void finish_setup(mjn *n)
{
    uint8_t buf[2 + 4 * MJN_CALL + 4 * 16], h[32], order[4];
    uint32_t seeds[4];
    int i, k = 0;
    buf[k++] = (uint8_t)(n->table >> 8); buf[k++] = (uint8_t)n->table;
    for (i = 0; i < 4; i++) {
        memset(buf + k, 0, MJN_CALL);
        memcpy(buf + k, n->call[i], slen(n->call[i]));
        k += MJN_CALL;
    }
    for (i = 0; i < 4; i++) { memcpy(buf + k, n->rands[i], 16); k += 16; }
    mj_sha256(buf, (uint32_t)k, h);
    for (i = 0; i < 4; i++)
        seeds[i] = (uint32_t)h[4 * i] | (uint32_t)h[4 * i + 1] << 8 | (uint32_t)h[4 * i + 2] << 16 | (uint32_t)h[4 * i + 3] << 24;
    for (i = 0; i < 4; i++) order[i] = (uint8_t)i;
    for (i = 3; i > 0; i--) {
        int j = h[16 + i] % (i + 1);
        uint8_t t = order[i]; order[i] = order[j]; order[j] = t;
    }
    n->cpu = 0;
    for (i = 0; i < 4; i++) {
        n->call_of[i] = order[i];
        n->seat_of[order[i]] = (uint8_t)i;
        if (order[i] >= n->ncall) n->cpu |= (uint8_t)(1 << i);   /* no station: the CPU plays it all game */
    }
    n->seat = n->seat_of[n->me];
    mj_game_init(n->g, &n->rules, seeds);
    n->state = MJN_S_PLAY;
    n->pst = P_START;
    n->subst = n->cpu;
}

/* ---- the onlooker without the wall ---- */
static void light_close_round(mjn *n)
{
    mjn_light *L = &n->light;
    if (L->ron) { L->ron = 0; L->pend_type = 0; L->kakan_seat = 0xFF; return; }
    if (L->kakan_seat != 0xFF) {
        L->meld[L->kakan_seat][L->kakan_idx].type = MJ_M_KAKAN;
        L->kakan_seat = 0xFF;
    }
    if (L->pend_type) {
        int s = L->pend_seat;
        if (L->nmeld[s] < 4) {
            L->meld[s][L->nmeld[s]].type = L->pend_type;
            L->meld[s][L->nmeld[s]].kind = L->pend_kind;
            L->meld[s][L->nmeld[s]].t1 = L->pend_t1;
            L->meld[s][L->nmeld[s]].t2 = L->pend_t2;
            L->nmeld[s]++;
        }
        L->pend_type = 0;
    }
}

static int light_line(mjn *n, const line_t *Ln)
{
    mjn_light *L = &n->light;
    mj_action a;
    uint8_t h[32];
    if (Ln->type == 'S' || Ln->type == 'C' || Ln->type == 'P' || Ln->type == 'O') return -1;
    chain_next(n->chain, Ln->l, Ln->len - 8, h);
    if (top20(h) != Ln->chain) { n->n_chain_bad++; return -1; }
    memcpy(n->chain, h, 32);
    switch (Ln->type) {
    case 'A':
        if (get_act(Ln->body, Ln->blen, &a)) return -1;
        light_close_round(n);
        if (a.type == MJ_A_DISCARD || a.type == MJ_A_RIICHI) {
            int p = Ln->who;
            if (L->nriver[p] < MJ_RIVER) L->river[p][L->nriver[p]++] = a.tile;
            L->resp_d = (uint8_t)p;
            L->pend_kind = MJ_KIND(a.tile);
        } else if (a.type == MJ_A_ANKAN) {
            int p = Ln->who;
            if (L->nmeld[p] < 4) { L->meld[p][L->nmeld[p]].type = MJ_M_ANKAN; L->meld[p][L->nmeld[p]++].kind = a.t1; }
        } else if (a.type == MJ_A_KAKAN) {
            if (a.t1 >= L->nmeld[Ln->who]) return -1;
            L->kakan_seat = (uint8_t)Ln->who; L->kakan_idx = a.t1;
        }
        emit(n, MJN_E_ACTION, Ln->who, &a, 0);
        break;
    case 'Y': {
        int t = 0;
        if (get_act(Ln->body, Ln->blen, &a)) return -1;
        if (a.type == MJ_A_RON) L->ron = 1;
        else if (a.type == MJ_A_PON) t = MJ_M_PON;
        else if (a.type == MJ_A_MINKAN) t = MJ_M_MINKAN;
        else if (a.type == MJ_A_CHI && !L->pend_type) t = MJ_M_CHI;
        if (t) {
            L->pend_type = (uint8_t)t;
            L->pend_seat = (uint8_t)Ln->who;
            L->pend_kind = MJ_KIND(a.tile);
            L->pend_t1 = a.t1;
            L->pend_t2 = a.t2;
        }
        emit(n, MJN_E_ACTION, Ln->who, &a, 0);
        break;
    }
    case 'E': {
        uint8_t d[32];
        light_close_round(n);
        if (n->watching == 1) { digest_light(n, d); emit(n, MJN_E_HAND_END, -1, 0, d); }
        n->watching = 3;  /* the game is over: nothing more to follow */
        break;
    }
    default:   /* 'D': a seat the CPU plays: its moves are not on the air */
        return -1;
    }
    n->next = (uint16_t)(Ln->seq + 1);
    return 0;
}

/* a hand start heard by the onlooker: follow from here */
static void watch_start(mjn *n, const line_t *L, uint16_t table)
{
    uint32_t v;
    int i, k, subst, opts;
    int32_t sc[4];
    uint8_t zero[32], h[32], d[32];
    if (L->blen < START_FIXED) return;
    if (n->watching == 1 && L->seq == n->next) {   /* the hand before ended: what we followed of it */
        light_close_round(n);
        digest_light(n, d);
        emit(n, MJN_E_HAND_END, -1, 0, d);
    }
    memset(zero, 0, 32);
    chain_next(zero, L->l, L->len - 8, h);
    if (top20(h) != L->chain) { n->n_chain_bad++; return; }
    opts = b32v(L->body[0]);
    subst = b32v(L->body[START_FIXED - 1]);
    if (get_bits(L->body + 1, 2, &v)) return;
    n->hand_no = (uint16_t)v;
    for (i = 0; i < 4; i++) {
        uint32_t s;
        if (get_bits(L->body + 10 + 3 * i, 3, &s)) return;
        sc[i] = ((int32_t)s - 16384) * 100;
    }
    n->table = table;
    n->opts = (uint8_t)opts;
    memcpy(n->chain, h, 32);
    n->chain_ok = 1;
    n->next = (uint16_t)(L->seq + 1);
    memset(n->pend_len, 0, sizeof n->pend_len);
    n->lost_notified = 0;
    n->subst = (uint8_t)subst;
    k = START_FIXED;
    if ((opts & MJN_O_WATCH_HANDS) && n->g && L->blen == START_FIXED + NCH(16) + NCH(29)) {
        uint8_t sb[16], rp[29];
        uint32_t seeds[4], hb, st;
        mj_rules r;
        if (get_bytes(L->body + k, 16, sb) || get_bytes(L->body + k + NCH(16), 29, rp) || mjn_rules_unpack(rp, &r)) return;
        for (i = 0; i < 4; i++)
            seeds[i] = (uint32_t)sb[4 * i] | (uint32_t)sb[4 * i + 1] << 8 | (uint32_t)sb[4 * i + 2] << 16 | (uint32_t)sb[4 * i + 3] << 24;
        get_bits(L->body + 6, 2, &hb);
        get_bits(L->body + 8, 2, &st);
        mj_game_resume(n->g, &r, seeds, n->hand_no, (uint8_t)b32v(L->body[3]), (uint8_t)b32v(L->body[4]),
                       (uint8_t)b32v(L->body[5]), (uint8_t)hb, (uint8_t)st, sc);
        n->rules = r;
        n->state = MJN_S_PLAY;
        n->pst = P_ACT;
        n->watching = 2;
    } else {
        uint32_t hb = 0, st = 0;
        memset(&n->light, 0, sizeof n->light);
        n->light.kakan_seat = 0xFF;
        get_bits(L->body + 6, 2, &hb);
        get_bits(L->body + 8, 2, &st);
        n->light.round = (uint8_t)b32v(L->body[3]); n->light.kyoku = (uint8_t)b32v(L->body[4]);
        n->light.dealer = (uint8_t)b32v(L->body[5]); n->light.honba = (uint8_t)hb; n->light.sticks = (uint8_t)st;
        memcpy(n->light.score, sc, sizeof sc);
        n->watching = subst ? 0 : 1;   /* the CPU's moves are not on the air: cannot follow */
    }
    emit(n, MJN_E_HAND_START, -1, 0, 0);
}

/* ---- the CPU seats and my own moves ---- */
static void send_move(mjn *n, char type, const mj_action *a)
{
    char b[7];
    act_body(b, a);
    send_log(n, type, b, 7);
}

static void advance(mjn *n)
{
    int guard;
    for (guard = 0; guard < 400 && n->state == MJN_S_PLAY; guard++) {
        char t = 0;
        int s = expect(n, &t);
        mj_action a;
        if (s < 0) return;
        if ((t == 'A' || t == 'Y') && (n->subst >> s & 1)) {
            if (cpu_move(n, s, t, &a) || apply_move(n, s, t, &a)) {
                if (n->role == MJN_WATCH) { n->watching = 0; return; }
                do_abort(n, 'C');
                return;
            }
            restart_wait(n);
            continue;
        }
        return;
    }
}

static void auto_move(mjn *n, char t, mj_action *out)
{
    mj_action acts[64];
    int k = legal_for(n, n->seat, t, acts, 64), i;
    memset(out, 0, sizeof *out);
    out->type = MJ_A_PASS;
    if (t == 'Y') return;
    for (i = 0; i < k; i++) if (acts[i].type == MJ_A_DISCARD && acts[i].tile == n->g->drawn) { *out = acts[i]; return; }
    for (i = 0; i < k; i++) if (acts[i].type == MJ_A_DISCARD) { *out = acts[i]; return; }
    if (k) *out = acts[0];
}

static void my_turn(mjn *n)
{
    char t = 0, b[MJN_MAXLINE];
    int s, k;
    if (n->role == MJN_WATCH) return;
    s = expect(n, &t);
    if (s < 0 || s != my_who(n)) return;
    switch (t) {
    case 'C': {   /* the host only */
        uint32_t rh = rh20(n);
        int i;
        if (n->role != MJN_HOST) return;
        b[0] = B32[n->opts & 31];
        put_bits(b + 1, rh, 4);
        k = 5;
        for (i = 0; i < n->ncall; i++) k += put_call(b + k, n->call[i], n->tag[i]);
        send_log(n, 'C', b, k);
        return;
    }
    case 'P': {
        uint8_t buf[MJN_CALL + 16], h[32];
        memset(buf, 0, MJN_CALL);
        memcpy(buf, n->call[n->me], slen(n->call[n->me]));
        memcpy(buf + MJN_CALL, n->rnd, 16);
        mj_sha256(buf, sizeof buf, h);
        put_bytes(b, h, 16);
        send_log(n, 'P', b, NCH(16));
        return;
    }
    case 'O':
        put_bytes(b, n->rnd, 16);
        send_log(n, 'O', b, NCH(16));
        return;
    case 'S':
        /* the person still looks at the hand's result: wait a little (the others wait 12 s) */
        if (n->hold && n->clk - n->wait_since < HOLD_MAX) return;
        k = start_body(n, b, n->subst & ~n->back_heard);
        send_log(n, 'S', b, k);
        return;
    case 'E':
        k = end_body(n, b);
        send_log(n, 'E', b, k);
        return;
    case 'A': case 'Y': {
        mj_action acts[64], a;
        int m = legal_for(n, n->seat, t, acts, 64);
        if (t == 'Y' && !m) {   /* nothing to call: answer "no" at once */
            memset(&a, 0, sizeof a);
            send_move(n, 'Y', &a);
            return;
        }
        if (!n->asking) { n->asking = 1; n->ask_since = n->clk; n->ask_id++; return; }
        if (n->clk - n->ask_since >= (t == 'A' ? ASK_TURN : ASK_CALL)) {
            auto_move(n, t, &a);
            n->n_auto++;
            n->asking = 0;
            send_move(n, t, &a);
        }
        return;
    }
    }
}

int mjn_need_choice(mjn *n, mj_action *acts, int max, uint32_t *ms_left, uint16_t *ask_id)
{
    char t = 0;
    int s, k;
    uint32_t lim, used;
    if (!n->asking || n->lost || n->suspect_on || n->state != MJN_S_PLAY) return 0;
    s = expect(n, &t);
    if (s != n->seat || (t != 'A' && t != 'Y')) return 0;
    k = legal_for(n, n->seat, t, acts, max);
    lim = t == 'A' ? ASK_TURN : ASK_CALL;
    used = n->clk - n->ask_since;
    if (ms_left) *ms_left = used >= lim ? 0 : lim - used;
    if (ask_id) *ask_id = n->ask_id;
    return k;
}

int mjn_choose(mjn *n, const mj_action *a)
{
    mj_action acts[64];
    char t = 0;
    int k, i;
    if (!n->asking || n->lost || n->suspect_on || n->state != MJN_S_PLAY || expect(n, &t) != n->seat) return -1;
    k = legal_for(n, n->seat, t, acts, 64);
    for (i = 0; i < k; i++)
        if (acts[i].type == a->type && acts[i].tile == a->tile && acts[i].t1 == a->t1 && acts[i].t2 == a->t2) {
            n->asking = 0;
            send_move(n, t, a);
            advance(n);
            flush(n);
            return 0;
        }
    return -1;
}

/* ---- waiting for others ---- */
/* the awaited line is sent without a person deciding (a "no" from a seat that cannot call, a
 * hand start, the end, the setup): it should be on the air within moments */
static int is_auto(const mjn *n, int s, char t)
{
    if (t == 'A') return 0;
    if (t == 'Y') return !(n->g->phase == MJ_PH_CALL && (n->g->need >> s & 1) && !(n->g->got >> s & 1));
    return t != 'S';   /* a hand start may wait for the dealer's look at the result (hold) */
}

static void timers(mjn *n)
{
    char t = 0;
    int s, nud;
    uint32_t T, Tq, w;
    if (n->role == MJN_WATCH || (n->state != MJN_S_PLAY && n->state != MJN_S_SETUP)) return;
    if (n->suspect_on && n->clk - n->suspect_at >= SUSPECT_MAX) {
        /* nobody holds that line any more: my record cannot be shown to be theirs: stop */
        n->suspect_on = 0;
        do_abort(n, 'O');
        return;
    }
    if (n->lost || n->suspect_on) return;
    s = expect(n, &t);
    if (s < 0) return;
    T = (t == 'A') ? WAIT_ACT : WAIT_SHORT;              /* the plan's limits: nudge, CPU */
    Tq = is_auto(n, s, t) ? WAIT_AUTO : T;               /* resend and ask again */
    w = n->clk - n->wait_since;
    /* my line was the last: if the answer to it is late, send it again */
    if (s != my_who(n) && n->next > 0 && ring_mine(n, (uint16_t)(n->next - 1)) &&
        n->resent < 3 && w >= Tq * (n->resent + 1u)) {
        queue_seq(n, (uint16_t)(n->next - 1));
        n->resent++;
        n->n_resend++;
    }
    /* a line nobody decides on is late: perhaps I missed it, ask for it */
    if (s != my_who(n) && t != 'A' && w >= Tq + Q_AFTER && n->clk - n->last_q >= Q_GAP) {
        send_ctrl(n, my_who(n), n->next, 'Q', "", 0);
        n->last_q = n->clk;
    }
    nud = nudger_of(n, s);
    if (nud != my_who(n) || s == my_who(n)) return;
    if (n->nudged < 3 && w >= 4 * T + NUDGE_GAP * n->nudged) {
        char b = (char)('0' + s);
        send_ctrl(n, my_who(n), n->next, 'N', &b, 1);
        n->nudged++;
        n->n_nudge++;
    }
    if ((n->x_seen >> s & 1) && n->state == MJN_S_PLAY && !(n->subst & ~n->cpu) && (t == 'A' || t == 'Y' || t == 'S' || t == 'E')) {
        char b = B32[s];   /* it said it stopped: no need to wait */
        n->x_seen &= (uint8_t)~(1 << s);
        send_log(n, 'D', &b, 1);
        return;
    }
    if (w >= 4 * T + SUBST_AFTER) {
        /* heard nobody else meanwhile: most likely I am the one cut off (out of range), not them */
        int i, heard = 0;
        for (i = 0; i < 4; i++)
            if (i != s && i != my_who(n) && n->clk - n->heard[i] < 4 * T + SUBST_AFTER) heard++;
        if (!heard) {
            if (n->state == MJN_S_PLAY) {
                n->lost = 1;
                n->lost_from = n->next;
                n->n_lost++;
                n->back_pending = 1;
                n->nout = 0;
            } else restart_wait(n);
        } else if (n->state == MJN_S_SETUP || (n->subst & ~n->cpu)) do_abort(n, 'L');
        else { char b = B32[s]; send_log(n, 'D', &b, 1); }
    }
}

/* ---- received lines ---- */
static void drain(mjn *n)
{
    int again = 1, i;
    while (again && (n->state == MJN_S_PLAY || n->state == MJN_S_SETUP || n->watching)) {
        again = 0;
        for (i = 0; i < MJN_PEND; i++)
            if (n->pend_len[i] && n->pend_seq[i] <= n->next) {
                line_t L;
                uint16_t tb;
                char tmp[MJN_MAXLINE];
                int len = n->pend_len[i];
                memcpy(tmp, n->pend[i], (unsigned)len);
                n->pend_len[i] = 0;
                if (n->pend_seq[i] < n->next || parse(tmp, len, &L, &tb)) continue;
                if (n->role == MJN_WATCH && n->watching == 1) { if (light_line(n, &L)) { n->watching = 0; emit(n, MJN_E_WATCH_LOST, -1, 0, 0); } }
                else if (accept(n, &L, 0) == 0) advance(n);
                again = 1;
            }
    }
    n->gap_on = 0;
    for (i = 0; i < MJN_PEND; i++) if (n->pend_len[i]) n->gap_on = 1;
}

/* a player far behind: start again from a hand start (it knows the seeds) */
static void resync(mjn *n)
{
    int i, best = -1;
    for (i = 0; i < MJN_PEND; i++)
        if (n->pend_len[i] && n->pend[i][9] == 'S' && (best < 0 || n->pend_seq[i] < n->pend_seq[best])) best = i;
    if (best < 0) return;
    {
        line_t L;
        uint16_t tb;
        uint32_t v, hb, st, sc;
        int32_t score[4];
        int k;
        char tmp[MJN_MAXLINE];
        int len = n->pend_len[best];
        memcpy(tmp, n->pend[best], (unsigned)len);
        if (parse(tmp, len, &L, &tb) || L.blen < START_FIXED) return;
        get_bits(L.body + 1, 2, &v);
        get_bits(L.body + 6, 2, &hb);
        get_bits(L.body + 8, 2, &st);
        for (k = 0; k < 4; k++) { get_bits(L.body + 10 + 3 * k, 3, &sc); score[k] = ((int32_t)sc - 16384) * 100; }
        uint32_t seeds[4];
        memcpy(seeds, n->g->seeds, sizeof seeds);
        mj_game_resume(n->g, &n->rules, seeds, (uint16_t)v, (uint8_t)b32v(L.body[3]), (uint8_t)b32v(L.body[4]),
                       (uint8_t)b32v(L.body[5]), (uint8_t)hb, (uint8_t)st, score);
        /* who the CPU plays: the start line says it for the hand to come; the seats from the dealer
         * up to its sender were the CPU's when it was sent */
        n->subst = (uint8_t)b32v(L.body[START_FIXED - 1]);
        for (k = n->g->dealer; (k & 3) != L.who; k++) n->subst |= (uint8_t)(1 << (k & 3));
        n->back_pending = (uint8_t)(n->subst >> n->seat & 1);
        n->pst = P_START;
        n->next = L.seq;
        n->n_resync++;
        for (k = 0; k < MJN_PEND; k++) if (n->pend_len[k] && n->pend_seq[k] < L.seq) n->pend_len[k] = 0;
        drain(n);
    }
}

/* begin again with the same link, game, rules and call (a new random from the old one) */
static void reinit(mjn *n, int role)
{
    char call[MJN_CALL + 1], ctrl[MJN_CTRL][48];
    uint8_t ctrl_len[MJN_CTRL], r[32];
    mjn_link lk = n->link;
    mj_rules rules = n->rules;
    int i = role == MJN_HOST || n->state == MJN_S_JOINING || n->state == MJN_S_IDLE ? 0 : n->me, opts = n->opts;
    uint16_t tag = n->tag[i < 4 ? i : 0];   /* the same station: its tag kept */
    memcpy(call, n->call[i < 4 ? i : 0], sizeof call);
    memcpy(ctrl, n->ctrl, sizeof ctrl);
    memcpy(ctrl_len, n->ctrl_len, sizeof ctrl_len);
    struct mjc *chat = n->chat;
    mj_sha256(n->rnd, 16, r);
    mjn_init(n, role, &lk, n->g, &rules, call, r, opts, n->event, n->event_ctx);
    if (chat) mjc_init(chat, n);   /* another table: the old one's chat goes */
    n->tag[0] = tag;
    memcpy(n->ctrl, ctrl, sizeof ctrl);
    memcpy(n->ctrl_len, ctrl_len, sizeof ctrl_len);
}

static void restart_as_guest(mjn *n) { reinit(n, MJN_GUEST); }

static void on_ctrl(mjn *n, const line_t *L, uint16_t table)
{
    const uint8_t *e;
    switch (L->type) {
    case 'R':   /* a recruit: a guest with the same rules answers */
        if (n->role == MJN_GUEST && table != n->table && n->state >= MJN_S_SETUP && n->state != MJN_S_ABORT) {
            /* our host recruits a new table: it closed ours (its closing word may have been lost) */
            char c[MJN_CALL + 1];
            uint16_t t;
            if (L->blen > 5 && get_call(L->body + 5, L->blen - 5, c, &t) > 0 && same_station(c, t, n->call[0], n->tag[0])) {
                restart_as_guest(n);
                emit(n, MJN_E_ABORT, 'N', 0, 0);
            }
        }
        if (n->role == MJN_GUEST && (n->state == MJN_S_IDLE || n->state == MJN_S_JOINING)) {
            uint32_t rh, my = rh20(n);
            if (L->blen < 5 || get_bits(L->body + 1, 4, &rh) || rh != my) return;
            n->refused = 0;   /* a new table: it may take this station */
            if (n->table && n->table != table) restart_as_guest(n);   /* another table: nothing of the old one kept */
            if (n->state == MJN_S_IDLE) {   /* a table recruits: ask to join */
                n->state = MJN_S_JOINING;
                n->table = table;
                n->next_join = n->clk + jitter(n, 1000, 5000);
            }
        }
        return;
    case 'J':
        if (n->role == MJN_HOST && n->state != MJN_S_RECRUIT && n->state != MJN_S_IDLE && table == n->table) {
            /* the game has begun: a station asks to join; it cannot, but the host is told */
            char c[MJN_CALL + 1];
            uint16_t t;
            int i;
            if (get_call(L->body, L->blen, c, &t) != L->blen) return;
            for (i = 0; i < n->ncall; i++)   /* one of the table still asking (it missed the table line) */
                if (same_station(c, t, n->call[i], n->tag[i])) return;
            if (!same_station(c, t, n->req_call, n->req_tag) || n->clk - n->req_at > 60000u) {
                memcpy(n->req_call, c, sizeof c);
                n->req_tag = t;
                n->n_req++;
                emit(n, MJN_E_JOIN_REQ, -1, 0, 0);
            }
            n->req_at = n->clk;
            return;
        }
        if (n->role == MJN_HOST && n->state == MJN_S_RECRUIT && table == n->table) {
            char c[MJN_CALL + 1];
            uint16_t t;
            int i;
            if (get_call(L->body, L->blen, c, &t) != L->blen) return;
            for (i = 0; i < n->ncall; i++) if (same_station(c, t, n->call[i], n->tag[i])) return;
            if (n->ncall < 4) { memcpy(n->call[n->ncall], c, sizeof c); n->tag[n->ncall++] = t; }
            if (n->ncall == 4) { n->state = MJN_S_SETUP; n->me = 0; restart_wait(n); }
        }
        return;
    }
    if (table != n->table || n->role == MJN_WATCH) return;
    if (n->state == MJN_S_JOINING) {   /* the others are past the table line: I missed it */
        if ((L->type == 'Q' || L->type == 'N') && n->clk - n->last_q >= Q_GAP) {
            send_ctrl(n, 0, 0, 'Q', "", 0);
            n->last_q = n->clk;
        }
        return;
    }
    switch (L->type) {
    case 'Q':   /* resend please */
        e = ring_find(n, L->seq);
        if (!e) return;
        if (e[2]) queue_seq(n, L->seq);
        else if (n->state == MJN_S_PLAY && nudger_of(n, L->who) == n->seat && !n->alt_on) {
            n->alt_on = 1; n->alt_seq = L->seq; n->alt_at = n->clk + ALT_DELAY;
        }
        n->n_q++;
        return;
    case 'N': {
        int s = L->blen == 1 ? L->body[0] - '0' : -1;
        if (s == my_who(n) && n->next < L->seq && n->clk - n->last_q >= Q_GAP) {
            send_ctrl(n, my_who(n), n->next, 'Q', "", 0);
            n->last_q = n->clk;
        } else if (ring_mine(n, L->seq)) queue_seq(n, L->seq);
        else if (s != my_who(n) && L->seq == n->next && n->clk - n->last_q >= Q_GAP) {
            /* I wait for the same line: say so (the nudger hears that it is not alone) */
            send_ctrl(n, my_who(n), n->next, 'Q', "", 0);
            n->last_q = n->clk;
        }
        return;
    }
    case 'B': {
        int s = L->blen == 1 ? L->body[0] - '0' : -1, i;
        if (s < 0 || s > 3 || !(n->subst >> s & 1)) return;
        n->back_heard |= (uint8_t)(1 << s);
        if (n->state == MJN_S_PLAY && nudger_of(n, s) == n->seat)
            for (i = 0; i < 8; i++) queue_seq(n, (uint16_t)(L->seq + i));
        return;
    }
    case 'X':
        n->n_x++;
        if (L->blen == 1 && L->body[0] == 'N' && n->role == MJN_GUEST) {
            /* the host closed this table to begin a new one: listen for its new recruit */
            restart_as_guest(n);
            emit(n, MJN_E_ABORT, 'N', 0, 0);
            return;
        }
        if (L->blen == 1 && L->body[0] == 'L' && (n->state == MJN_S_PLAY || n->state == MJN_S_SETUP)) {
            /* the table stops: a second station fell silent, or one did before the game began */
            n->state = MJN_S_ABORT;
            emit(n, MJN_E_ABORT, 'L', 0, 0);
        }
        /* any other reason: that station stopped (its record differs): the CPU takes its seat at its
         * next turn (timers) */
        if (n->state == MJN_S_PLAY && L->who != n->seat) n->x_seen |= (uint8_t)(1 << L->who);
        return;
    }
}

static void on_line(mjn *n, const char *l, int len)
{
    line_t L;
    uint16_t table;
    int r = parse(l, len, &L, &table);
    if (r == -2) { n->n_bad_crc++; return; }
    if (r) return;
    n->n_rx++;
    if (table == n->table) n->heard[L.who] = n->clk;
    if (L.type == 'R' || L.type == 'J' || L.type == 'Q' || L.type == 'N' || L.type == 'B' || L.type == 'X') { on_ctrl(n, &L, table); return; }
    if (n->alt_on && L.seq == n->alt_seq && table == n->table) n->alt_on = 0;
    if (n->role == MJN_WATCH) {
        if (L.type == 'S' && (!n->watching || table == n->table) && L.seq >= n->next) {
            watch_start(n, &L, table);
            drain(n);
            return;
        }
        if (!n->watching || table != n->table || n->watching == 3) return;
        if (L.seq < n->next) { n->n_dup++; return; }
        if (L.seq > n->next) {
            store_pending(n, &L);
            if (!n->lost_notified) { n->lost_notified = 1; emit(n, MJN_E_WATCH_LOST, 0, 0, 0); }
            return;
        }
        if (n->watching == 1) {
            if (light_line(n, &L)) { n->watching = 0; emit(n, MJN_E_WATCH_LOST, -1, 0, 0); }
        } else if (accept(n, &L, 0) == 0) {
            advance(n);
            if (n->g->phase == MJ_PH_GAME_OVER && L.type == 'E') n->watching = 3;
        }
        n->lost_notified = 0;
        drain(n);
        return;
    }
    if (n->role == MJN_GUEST && n->state == MJN_S_IDLE && n->refused && table == n->table &&
        n->clk - n->req_at >= REQ_AGAIN) {   /* still turned away from this table: ask again now and then */
        char b[MJN_CALL + 4];
        send_ctrl(n, 0, 0, 'J', b, put_call(b, n->call[0], n->tag[0]));
        n->req_at = n->clk;
    }
    if (n->role == MJN_GUEST && n->state == MJN_S_IDLE && !n->refused && L.seq > 0) {
        /* a table already under way: ask to join (the host is told; the table line, asked for
         * below, will show that this station is not at it) */
        n->state = MJN_S_JOINING;
        n->table = table;
        n->next_join = n->clk + jitter(n, 1000, 5000);
    }
    if (table != n->table) return;
    if (n->state == MJN_S_JOINING) {
        if (L.type == 'C' && L.seq == 0) {
            char c[4][MJN_CALL + 1];
            uint16_t t;
            int i, k = 5, me = -1;
            for (i = 0; i < 4 && k < L.blen; i++) {
                int x = get_call(L.body + k, L.blen - k, c[i], &t);
                if (x < 0) return;
                k += x;
                if (same_station(c[i], t, n->call[0], n->tag[0])) me = i;   /* my call sign and my tag */
            }
            if (me < 0) {   /* not at this table: ask once more, so the host sees it, and stop */
                char b[MJN_CALL + 4];
                send_ctrl(n, 0, 0, 'J', b, put_call(b, n->call[0], n->tag[0]));
                n->req_at = n->clk;
                n->state = MJN_S_IDLE;
                n->refused = 1;
                emit(n, MJN_E_REFUSED, -1, 0, 0);
                return;
            }
            n->state = MJN_S_SETUP;
            n->next = 0;
            if (accept(n, &L, 0) == 0) { n->me = (uint8_t)me; drain(n); }
            return;
        }
        if (L.seq > 0) {   /* the table line was missed */
            store_pending(n, &L);
            if (n->clk - n->last_q >= Q_GAP) { send_ctrl(n, 0, 0, 'Q', "", 0); n->last_q = n->clk; }
        }
        return;
    }
    if (n->state != MJN_S_PLAY && n->state != MJN_S_SETUP && n->state != MJN_S_OVER) return;
    if (n->lost) {   /* wait for a hand start and begin again there */
        if (L.type == 'S' && L.seq >= n->lost_from) {
            n->lost = 0;
            memset(n->pend_len, 0, sizeof n->pend_len);
            store_pending(n, &L);
            resync(n);
        }
        return;
    }
    if (n->suspect_on && L.seq == n->suspect) {
        const uint8_t *e = ring_find(n, L.seq);
        if (e && e[3] == L.len && same(e + 4, L.l, L.len) && n->suspect > 0 &&
            n->suspect + SUSPECT_DEPTH > n->next) {   /* the same: look one further back */
            n->suspect--;
            n->suspect_at = n->clk;
            send_ctrl(n, my_who(n), n->suspect, 'Q', "", 0);
            return;
        }
        n->suspect_on = 0;
        if (e && (e[3] != L.len || !same(e + 4, L.l, L.len))) {
            /* they have another line there (mine was not heard, say): my record differs. Stop */
            do_abort(n, 'O');
            return;
        }
        /* my lines are theirs: the line that did not fit came from a station out of step; it will
         * find that out itself */
        n->n_wrong_line++;
        return;
    }
    if (L.seq < n->next) {
        n->n_dup++;
        /* someone resends the line before my last one: they wait for mine */
        if (L.seq + 2 == n->next && ring_mine(n, (uint16_t)(n->next - 1)) &&
            !(n->impl_seq == n->next - 1 && n->clk - n->impl_at < 3000)) {
            queue_seq(n, (uint16_t)(n->next - 1));
            n->impl_seq = (uint16_t)(n->next - 1);
            n->impl_at = n->clk;
        }
        return;
    }
    if (n->state == MJN_S_OVER) return;
    if (L.seq > n->next) {
        store_pending(n, &L);
        if (!n->gap_on) { n->gap_on = 1; n->gap_since = n->clk; }
        if (n->clk - n->last_q >= Q_GAP) {
            send_ctrl(n, my_who(n), n->next, 'Q', "", 0);
            n->last_q = n->clk;
        }
        return;
    }
    if (accept(n, &L, 0) == 0) { advance(n); drain(n); }
}

/* ---- set up and poll ---- */
void mjn_init(mjn *n, int role, const mjn_link *link, mj_game *g, const mj_rules *r,
              const char *call, const uint8_t rnd16[16], int opts, mjn_event_fn ev, void *ev_ctx)
{
    uint32_t h;
    int l = (int)slen(call);
    memset(n, 0, sizeof *n);
    n->link = *link;
    n->g = g;
    n->event = ev;
    n->event_ctx = ev_ctx;
    n->role = (uint8_t)role;
    n->opts = (uint8_t)opts;
    if (r) n->rules = *r;
    h = rules_hash(&n->rules);
    n->rules_hash[0] = (uint8_t)(h >> 12); n->rules_hash[1] = (uint8_t)(h >> 4); n->rules_hash[2] = (uint8_t)(h << 4);
    if (l > MJN_CALL) l = MJN_CALL;
    memcpy(n->call[0], call, (unsigned)l);
    n->ncall = 1;
    if (rnd16) memcpy(n->rnd, rnd16, 16);
    n->tag[0] = (uint16_t)((n->rnd[6] | n->rnd[7] << 8) & MJN_TAG);   /* this station's tag (not 0) */
    if (!n->tag[0]) n->tag[0] = 1;
    n->rng = (uint32_t)n->rnd[0] | (uint32_t)n->rnd[1] << 8 | (uint32_t)n->rnd[2] << 16 | (uint32_t)n->rnd[3] << 24 | 1u;
    n->seat = 0xFF;
    n->light.kakan_seat = 0xFF;
    n->last_now = link->now_ms(link->ctx);
    n->last_q = n->clk - Q_GAP;
    if (role == MJN_HOST) {
        n->state = MJN_S_RECRUIT;
        n->table = (uint16_t)((n->rnd[4] | n->rnd[5] << 8) & 1023);
        n->last_recruit = n->clk - RECRUIT_GAP;
    }
}

void mjn_poll(mjn *n)
{
    char line[MJN_MAXLINE + 1];
    uint32_t now = n->link.now_ms(n->link.ctx);
    int len, guard = 0, heard = n->link.air_busy(n->link.ctx) != 0;
    if (!heard) n->clk += now - n->last_now;
    n->last_now = now;
    while (guard++ < 16 && (len = n->link.recv(n->link.ctx, line, MJN_MAXLINE)) > 0) {
        int a, b;
        heard = 1;
        for (a = 0; a < len; a = b + 1) {   /* a link may hand over both lines of a transmission at once */
            for (b = a; b < len && line[b] != '\r'; b++) ;
            if (line[a] == 'M') on_line(n, line + a, b - a);
            else if (n->chat) mjc_heard(n->chat, n, line + a, b - a);
        }
    }
    if (n->role == MJN_HOST && n->state == MJN_S_RECRUIT && n->clk - n->last_recruit >= RECRUIT_GAP) {
        char b[24];
        uint32_t rh = rh20(n);
        int k;
        b[0] = B32[n->opts & 31];
        put_bits(b + 1, rh, 4);
        k = 5 + put_call(b + 5, n->call[0], n->tag[0]);
        send_ctrl(n, 0, 0, 'R', b, k);
        n->last_recruit = n->clk;
    }
    if (n->role == MJN_GUEST && n->state == MJN_S_JOINING && (int32_t)(n->clk - n->next_join) >= 0) {
        char b[MJN_CALL + 4];
        int k = put_call(b, n->call[0], n->tag[0]);
        send_ctrl(n, 0, 0, 'J', b, k);
        n->next_join = n->clk + jitter(n, 5000, 10000);
    }
    if (n->role != MJN_WATCH && (n->state == MJN_S_PLAY || n->state == MJN_S_SETUP)) {
        if (!n->lost && !n->suspect_on) { advance(n); my_turn(n); advance(n); }
        timers(n);
        if (n->gap_on && !n->lost) {
            if (n->clk - n->last_q >= Q_GAP) { send_ctrl(n, my_who(n), n->next, 'Q', "", 0); n->last_q = n->clk; }
            if (n->state == MJN_S_PLAY && n->clk - n->gap_since >= RESYNC_AFTER) resync(n);
        }
        if (n->alt_on && (int32_t)(n->clk - n->alt_at) >= 0) { n->alt_on = 0; queue_seq(n, n->alt_seq); }
        if (n->back_pending && n->state == MJN_S_PLAY && ((n->subst >> n->seat & 1) || n->lost) &&
            n->clk - n->back_last >= BACK_GAP) {
            char b = (char)('0' + n->seat);
            send_ctrl(n, n->seat, n->next, 'B', &b, 1);
            n->back_last = n->clk;
        }
    }
    if (n->role == MJN_WATCH && n->watching == 2) advance(n);
    flush(n);
    if (n->chat && mjc_poll(n->chat, n, now, heard) && !n->nout) {   /* the chat line on its own */
        int k = mjc_line(n->chat, n, line, MJN_MAXLINE);
        if (k && !n->link.send(n->link.ctx, line, k, 2)) {
            mjc_gone(n->chat);
            n->chat->next_alone = now + MJC_ALONE_GAP;
            n->chat->n_alone++;
            n->n_tx++;
        }
    }
}

int mjn_waiting_for(const mjn *n)
{
    char t = 0;
    if (n->role == MJN_WATCH || n->lost || n->suspect_on) return -1;
    return expect(n, &t);
}

int mjn_start_now(mjn *n)
{
    if (n->role != MJN_HOST || n->state != MJN_S_RECRUIT) return -1;
    n->state = MJN_S_SETUP;   /* the stations heard so far; the CPU plays the empty seats */
    n->me = 0;
    restart_wait(n);
    return 0;
}

int mjn_new_table(mjn *n)
{
    char b = 'N';
    if (n->role != MJN_HOST) return -1;
    send_ctrl(n, my_who(n), n->next, 'X', &b, 1);   /* sent before the new recruit (kept by reinit) */
    reinit(n, MJN_HOST);
    return 0;
}
