/* SPDX-License-Identifier: MIT */
/* The FT4 table (mj_ft4t.h). No malloc, no floating point beyond the tone. */
#include <string.h>
#include "mj_ft4t.h"

/* kinds as sent (version 2 of the layout: one generic action) */
enum { K_JOIN = MJF_K_JOIN, K_TABLE = MJF_K_TABLE, K_RULES = MJF_K_RULES, K_COMMIT = MJF_K_COMMIT,
       K_REVEAL = MJF_K_REVEAL, K_ACT = MJF_K_DISCARD, K_ANSWER = MJF_K_ANSWER, K_DECIDE = MJF_K_DECIDE,
       K_RESEND = MJF_K_RESEND, K_PAUSE = MJF_K_PAUSE };
enum { W_ENTRY, W_ANSWER, W_COMMIT, W_REVEAL };   /* what a RESEND asks for */
#define NONE 0xFFu
#ifndef QUIET_ASK
#define QUIET_ASK 2u                               /* slots without news before asking */
#endif
#ifndef QUIET_WATCH
#define QUIET_WATCH 4u                             /* an onlooker: before asking (8 in play: none behind seen) */
#endif

static uint32_t rnd(mjt *t) { t->rng ^= t->rng << 13; t->rng ^= t->rng >> 17; t->rng ^= t->rng << 5; return t->rng; }
static uint32_t top(const uint8_t h[32], int bits) { return ((uint32_t)h[0] << 24 | (uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3]) >> (32 - bits); }

static uint16_t call_hash(const char *call)
{
    uint8_t h[32];
    mj_sha256((const uint8_t *)call, (uint32_t)strlen(call), h);
    return (uint16_t)top(h, 12);
}

/* a station: its call sign's hash and its tag (two stations with one call sign are two stations) */
static uint16_t station_id(uint16_t ch, uint16_t tag)
{
    uint8_t b[4] = {(uint8_t)(ch >> 8), (uint8_t)ch, (uint8_t)(tag >> 8), (uint8_t)tag}, h[32];
    uint16_t id;
    mj_sha256(b, 4, h);
    id = (uint16_t)top(h, 12);
    return id ? id : 1;
}

static void put49(mjf_msg *m, int pos, const uint8_t v[7])
{
    int i;
    for (i = 0; i < 49; i++) mjf_put(m, pos + i, 1, (uint32_t)(v[i >> 3] >> (7 - (i & 7)) & 1u));
}

static void get49(const mjf_msg *m, int pos, uint8_t v[7])
{
    int i;
    memset(v, 0, 7);
    for (i = 0; i < 49; i++) if (mjf_get(m, pos + i, 1)) v[i >> 3] |= (uint8_t)(0x80u >> (i & 7));
}

/* the rules as bytes (the same packing as the FM and DV tables' mjn_rules_pack) */
static void put16(uint8_t *o, int32_t v) { o[0] = (uint8_t)((uint32_t)v >> 8); o[1] = (uint8_t)v; }
static uint32_t rules24(const mj_rules *r)
{
    uint8_t p[29], h[32];
    int i;
    p[0] = r->east_only; p[1] = r->red[0]; p[2] = r->red[1]; p[3] = r->red[2];
    p[4] = r->kuitan; p[5] = r->atozuke; p[6] = r->kiriage; p[7] = r->kazoe;
    p[8] = r->double_yakuman; p[9] = r->yakuman_stack; p[10] = r->head_bump;
    p[11] = r->triple_ron_draw; p[12] = r->bust_end; p[13] = r->double_wind_fu;
    p[14] = r->renchan_tenpai; p[15] = r->sticks_to_top; p[16] = r->agari_yame;
    put16(p + 17, r->start_points / 100);
    put16(p + 19, r->return_points / 100);
    for (i = 0; i < 4; i++) put16(p + 21 + 2 * i, r->uma[i] / 100);
    mj_sha256(p, 29, h);
    return top(h, 24);
}

static void common(mjt *t, mjf_msg *m, int kind, int seat, int seq)
{
    memset(m, 0, sizeof *m);
    mjf_common(m, t->table, (uint32_t)kind, (uint32_t)seat & 3u, (uint32_t)seq & 63u);
}

static int me_seat_or_order(const mjt *t) { return t->state == MJT_PLAY || t->state == MJT_OVER ? t->seat : t->order; }

/* ---- the game: CPU seats, choices, entries ---- */
static int cpu_pick(const mj_game *g, int seat, const mj_action *acts, int n)
{
    mj_view v;
    mj_get_view(g, seat, &v);
    return mj_cpu_choose(&v, acts, n);
}

static int same_act(const mj_action *a, const mj_action *b)
{
    return a->type == b->type && a->tile == b->tile && a->t1 == b->t1 && a->t2 == b->t2;
}

/* the seats that answer a discard and the one that decides:
 * the decider is the first station among the next seat, the discarder, the opposite, the previous */
static int decider(const mjt *t, int d)
{
    static const uint8_t ORDER[4] = {1, 0, 2, 3};
    int i;
    for (i = 0; i < 4; i++) {
        int s = (d + ORDER[i]) & 3;
        if (t->order_of[s] != NONE) return s;
    }
    return d;
}

static void chain_add(mjt *t, mjf_msg *m, int chk_pos)
{
    uint8_t b[41], h[32];
    mjf_put(m, chk_pos, 14, 0);
    memcpy(b, t->chain, 32);
    memcpy(b + 32, m->b, 9);
    mj_sha256(b, 41, h);
    memcpy(t->chain, h, 32);
    mjf_put(m, chk_pos, 14, top(h, 14));
}

static int chk_pos_of(int kind) { return kind == K_ACT ? 56 : 54; }

/* an action of the turn's seat, or a decision on a discard: applied to the game; -1 not legal */
static int apply_act(mjt *t, const mj_action *a, int seat)
{
    mj_action acts[64];
    int n = mj_legal(t->g, seat, acts, 64), i;
    for (i = 0; i < n && !same_act(&acts[i], a); i++) ;
    if (i == n) return -1;
    return mj_submit(t->g, seat, &acts[i]);
}

static int apply_decide(mjt *t, const mjf_msg *m)
{
    mj_game *g = t->g;
    uint32_t ron = mjf_get(m, 22, 4), cs = mjf_get(m, 26, 2), ct = mjf_get(m, 28, 4);
    int s;
    uint8_t need = g->need;
    for (s = 0; s < 4; s++) {
        mj_action acts[64], want;
        int n, i;
        if (!(need >> s & 1)) continue;
        n = mj_legal(g, s, acts, 64);
        memset(&want, 0, sizeof want);
        if (ron >> s & 1) want.type = MJ_A_RON;
        else if ((uint32_t)s == cs && ct != MJ_A_PASS) {
            want.type = (uint8_t)ct;
            want.t1 = (uint8_t)mjf_get(m, 32, 8);
            want.t2 = (uint8_t)mjf_get(m, 40, 8);
        } else want.type = MJ_A_PASS;
        for (i = 0; i < n; i++)
            if (acts[i].type == want.type && ((want.type != MJ_A_CHI && want.type != MJ_A_PON) || (acts[i].t1 == want.t1 && acts[i].t2 == want.t2)))
                break;
        if (i == n || mj_submit(g, s, &acts[i])) return -1;
    }
    return 0;
}

/* a new entry of mine: numbered, chained, applied by the caller, queued to send */
static void queue_new(mjt *t, const mjf_msg *m);
static void add_entry(mjt *t, mjf_msg *m, int kind)
{
    chain_add(t, m, chk_pos_of(kind));
    t->log[t->have % MJT_LOG] = *m;
    t->have++;
    t->n_entries++;
}

/* my choice for a seat I play: the choose callback over the legal actions (PASS when none);
 * 0 = not decided yet (a person thinking: the engine waits, nothing is sent meanwhile) */
static int my_choice(mjt *t, int seat, mj_action *out)
{
    mj_action acts[64];
    int n = mj_legal(t->g, seat, acts, 64), k;
    memset(out, 0, sizeof *out);
    out->type = MJ_A_PASS;
    if (n <= 0) return 1;
    k = t->choose ? t->choose(t->ctx, t->g, seat, acts, n) : cpu_pick(t->g, seat, acts, n);
    if (k < 0) return 0;
    if (k >= n) k = 0;
    *out = acts[k];
    return 1;
}

static void emit(mjt *t, int e, int seat, const mj_action *a)
{
    if (t->event) t->event(t->event_ctx, e, seat, a, t->chain);
}

static void answers_reset(mjt *t)
{
    if (t->ans_for == t->have && (t->ans_got || t->my_ans_for_valid)) return;
    t->ans_for = t->have;
    t->ans_got = 0;
    t->my_ans_for_valid = 0;
}

static mj_action cpu_answer(const mjt *t, int s)
{
    mj_action acts[64], pass;
    int n = mj_legal(t->g, s, acts, 64);
    memset(&pass, 0, sizeof pass);
    pass.type = MJ_A_PASS;
    return n > 0 ? acts[cpu_pick(t->g, s, acts, n)] : pass;
}

/* go on as far as the record and the CPU seats allow */
static void advance(mjt *t)
{
    int guard;
    t->thinking = 0;
    for (guard = 0; guard < 600 && t->state == MJT_PLAY; guard++) {
        mj_game *g = t->g;
        if (g->phase == MJ_PH_GAME_OVER) { t->state = MJT_OVER; emit(t, MJT_E_GAME_OVER, -1, 0); return; }
        if (g->phase == MJ_PH_HAND_OVER) {
            emit(t, MJT_E_HAND_END, -1, 0);           /* the screen copies the finished hand now */
            mj_next_hand(g);
            if (g->phase != MJ_PH_GAME_OVER) emit(t, MJT_E_HAND_START, g->dealer, 0);
            continue;
        }
        if (g->phase == MJ_PH_TURN) {
            int x = g->turn;
            if (t->order_of[x] == NONE) {               /* the CPU's seat: every station the same */
                mj_action acts[64];
                int n = mj_legal(g, x, acts, 64);
                if (n <= 0 || mj_submit(g, x, &acts[cpu_pick(g, x, acts, n)])) { if (!t->why) t->why = 1; t->state = MJT_BAD; t->n_bad++; return; }
                continue;
            }
            if (x != t->seat) return;                   /* its station's ACT is awaited */
            {
                mj_action a;
                mjf_msg m;
                if (!my_choice(t, x, &a)) { t->thinking = 1; return; }   /* its person is thinking */
                common(t, &m, K_ACT, x, t->have);
                mjf_put(&m, 22, 4, a.type); mjf_put(&m, 26, 8, a.tile); mjf_put(&m, 34, 8, a.t1); mjf_put(&m, 42, 8, a.t2);
                mjf_put(&m, 50, 6, (t->have + 1u) & 63u);
                if (apply_act(t, &a, x)) { if (!t->why) t->why = 2; t->state = MJT_BAD; t->n_bad++; return; }
                add_entry(t, &m, K_ACT);
                queue_new(t, &m);
                t->quiet = 0;
            }
            continue;
        }
        if (g->phase == MJ_PH_CALL) {
            int d = g->last_from, dec = decider(t, d), s, ok = 1;
            answers_reset(t);
            for (s = 1; s < 4; s++) {                   /* the seats after the discarder */
                int q = (d + s) & 3;
                if (t->ans_got >> q & 1) continue;
                if (t->order_of[q] == NONE) { t->ans[q] = cpu_answer(t, q); t->ans_got |= (uint8_t)(1 << q); }
                else if (q == t->seat) {
                    if (!my_choice(t, q, &t->ans[q])) { ok = 0; t->thinking = 1; continue; }   /* thinking: no answer yet */
                    t->ans_got |= (uint8_t)(1 << q);
                    if (q != dec) {                     /* an answerer: always sends, a pass too */
                        common(t, &t->my_ans, K_ANSWER, q, t->have);
                        mjf_put(&t->my_ans, 22, 4, t->ans[q].type);
                        mjf_put(&t->my_ans, 26, 8, t->ans[q].t1);
                        mjf_put(&t->my_ans, 34, 8, t->ans[q].t2);
                        mjf_put(&t->my_ans, 42, 6, t->have & 63u);
                        t->my_ans_for_valid = 1;
                        queue_new(t, &t->my_ans);
                    }
                } else ok = 0;
            }
            if (dec != t->seat || !ok) return;          /* the decision (or answers) awaited */
            {
                mjf_msg m;
                uint32_t ron = 0, cs = 0, ct = MJ_A_PASS, t1 = 0, t2 = 0;
                for (s = 1; s < 4; s++) {
                    int q = (d + s) & 3;
                    const mj_action *a = &t->ans[q];
                    if (a->type == MJ_A_RON) ron |= 1u << q;
                    else if (a->type != MJ_A_PASS && (ct == MJ_A_PASS || (ct == MJ_A_CHI && a->type != MJ_A_CHI))) {
                        cs = (uint32_t)q; ct = a->type; t1 = a->t1; t2 = a->t2;
                    }
                }
                common(t, &m, K_DECIDE, t->seat, t->have);
                mjf_put(&m, 22, 4, ron); mjf_put(&m, 26, 2, cs); mjf_put(&m, 28, 4, ct);
                mjf_put(&m, 32, 8, t1); mjf_put(&m, 40, 8, t2); mjf_put(&m, 48, 6, (t->have + 1u) & 63u);
                if (apply_decide(t, &m)) { if (!t->why) t->why = 3; t->state = MJT_BAD; t->n_bad++; return; }
                add_entry(t, &m, K_DECIDE);
                queue_new(t, &m);
                t->quiet = 0;
            }
            continue;
        }
        return;
    }
}

/* ---- setting up ---- */
static void my_random(mjt *t, uint8_t half[2][7])
{
    int p, i;
    for (p = 0; p < 2; p++) for (i = 0; i < 7; i++) half[p][i] = (uint8_t)rnd(t);
    half[0][6] &= 0x80u; half[1][6] &= 0x80u;      /* 49 bits each */
}

static void commitment(const mjt *t, int order, const uint8_t half[2][7], uint8_t out[7])
{
    uint8_t b[4 + 14], h[32];
    b[0] = (uint8_t)(t->table >> 8); b[1] = (uint8_t)t->table;
    b[2] = (uint8_t)(t->id[order] >> 8); b[3] = (uint8_t)t->id[order];
    memcpy(b + 4, half[0], 7); memcpy(b + 11, half[1], 7);
    mj_sha256(b, sizeof b, h);
    memcpy(out, h, 7);
    out[6] &= 0x80u;
}

static void start_play(mjt *t)
{
    uint8_t b[2 + 8 + 4 * 14], h[32];
    uint32_t seeds[4];
    int o, i, r;
    b[0] = (uint8_t)(t->table >> 8); b[1] = (uint8_t)t->table;
    for (o = 0; o < 4; o++) { b[2 + 2 * o] = (uint8_t)(t->id[o] >> 8); b[3 + 2 * o] = (uint8_t)t->id[o]; }
    for (o = 0; o < 4; o++) { memcpy(b + 10 + 14 * o, t->reveal[o][0], 7); memcpy(b + 17 + 14 * o, t->reveal[o][1], 7); }
    mj_sha256(b, sizeof b, h);
    for (i = 0; i < 4; i++) seeds[i] = (uint32_t)h[4 * i] | (uint32_t)h[4 * i + 1] << 8 | (uint32_t)h[4 * i + 2] << 16 | (uint32_t)h[4 * i + 3] << 24;
    r = h[20] & 3;                                  /* the seats: the orders turned by r */
    memset(t->order_of, NONE, 4);
    for (o = 0; o < 4; o++) t->seat_of[o] = (uint8_t)((o + r) & 3);
    for (o = 0; o < t->nst; o++) t->order_of[t->seat_of[o]] = (uint8_t)o;
    t->seat = t->order < 4 ? t->seat_of[t->order] : NONE;
    mj_game_init(t->g, &t->rules, seeds);
    memcpy(t->chain, h, 32);
    t->have = 0;
    t->ans_for = 0xFFFF;
    t->state = MJT_PLAY;
    t->quiet = 0;
    emit(t, MJT_E_HAND_START, t->g->dealer, 0);
    advance(t);
}


static void setup_check(mjt *t)
{
    uint8_t all = (uint8_t)((1u << t->nst) - 1u);
    int o;
    if (t->have_reveal[0] != all || t->have_reveal[1] != all || t->have_commit != all) return;
    for (o = 0; o < t->nst; o++) {
        uint8_t c[7];
        commitment(t, o, t->reveal[o], c);
        if (memcmp(c, t->commit[o], 7)) { if (!t->why) t->why = 4; t->state = MJT_BAD; t->n_bad++; return; }
    }
    start_play(t);
}

/* ---- sending ---- */
static void queue_new(mjt *t, const mjf_msg *m) { if (t->nout < 4) t->out[t->nout++] = *m; }

void mjt_init(mjt *t, int host, int want_nst, const char *call, const uint8_t rnd16[16], const mj_rules *r,
              mj_game *g, mjt_choose_fn choose, void *ctx)
{
    size_t l = strlen(call);
    memset(t, 0, sizeof *t);
    if (l > MJT_CALL) l = MJT_CALL;
    memcpy(t->call, call, l);
    t->rng = ((uint32_t)rnd16[0] | (uint32_t)rnd16[1] << 8 | (uint32_t)rnd16[2] << 16 | (uint32_t)rnd16[3] << 24) | 1u;
    t->tag = (uint16_t)(rnd16[4] | rnd16[5] << 8);
    if (!t->tag) t->tag = 1;
    t->myid = station_id(call_hash(t->call), t->tag);
    if (r) t->rules = *r; else mj_rules_default(&t->rules);
    t->rules24 = rules24(&t->rules);
    t->g = g;
    t->choose = choose;
    t->ctx = ctx;
    t->watch = host == MJT_WATCH;
    if (t->watch) { host = 0; t->order = NONE; }
    t->host = (uint8_t)host;
    t->move_to = NONE;
    t->region = (uint8_t)(rnd(t) % MJT_NREG);      /* two hosts beginning together: seldom in one */
    t->scan_at = 0xFFFFFFFFu;
    t->want_nst = (uint8_t)want_nst;
    memset(t->order_of, NONE, 4);
    if (host) {
        t->state = MJT_RECRUIT;
        t->table = (uint16_t)(1 + rnd(t) % 1023);
        t->id[0] = t->myid;
        t->nst = 1;
        t->order = 0;
        t->hold = 1;                              /* listen first: another table on this frequency? */
        t->hold_at = 0xFFFFFFFFu;
    } else t->state = MJT_IDLE;
}

/* the table's number and rules, and its host (a guest pairs it with the CQ's call sign) */
static void rules_msg(mjt *t, mjf_msg *m)
{
    common(t, m, K_RULES, 0, 0);
    mjf_put(m, 22, 24, t->rules24);
    mjf_put(m, 46, 4, 1);
    mjf_put(m, 50, 2, 1);
    mjf_put(m, 56, 12, call_hash(t->call));
}

static void send_table(mjt *t)
{
    mjf_msg m;
    int o;
    common(t, &m, K_TABLE, 0, 0);
    for (o = 0; o < 4; o++) mjf_put(&m, 22 + 12 * o, 12, t->id[o]);
    queue_new(t, &m);
}

void mjt_events(mjt *t, mjt_event_fn fn, void *ctx) { t->event = fn; t->event_ctx = ctx; }

void mjt_start_now(mjt *t)
{
    if (t->state != MJT_RECRUIT) return;
    t->state = MJT_SETUP;
    t->id_slot = t->slot - MJT_ID_EVERY;          /* identify first, in my own slot */
    {   /* the rules line once more before the table line: an onlooker that heard only the CQ so far has
         * no table number yet, and the table line comes once (seen: such onlookers never followed) */
        mjf_msg m;
        rules_msg(t, &m);
        queue_new(t, &m);
    }
    send_table(t);
    my_random(t, t->mine);
}

/* a table again from the start: my call sign, tag, rules, game, callbacks and clock kept */
static void restart(mjt *t, int host)
{
    mjt_choose_fn ch = t->choose;
    mjt_event_fn ev = t->event;
    void *cx = t->ctx, *ec = t->event_ctx;
    mj_rules r = t->rules;
    mj_game *g = t->g;
    char call[MJT_CALL + 1];
    uint8_t b[16];
    uint16_t tag = t->tag;
    uint32_t slot = t->slot, ids = t->id_slot;
    uint8_t region = t->region, stay = t->stay;
    uint16_t old = t->table;
    int i, want = t->want_nst, watch = t->watch, wtx = t->w_tx;
    memcpy(call, t->call, sizeof call);
    for (i = 0; i < 16; i++) b[i] = (uint8_t)rnd(t);
    mjt_init(t, host ? 1 : watch ? MJT_WATCH : 0, want, call, b, &r, g, ch, cx);
    t->tag = tag;
    t->myid = station_id(call_hash(t->call), tag);
    if (host) t->id[0] = t->myid;
    t->event = ev; t->event_ctx = ec;
    t->slot = slot; t->id_slot = ids;
    t->w_tx = (uint8_t)wtx;                       /* an onlooker that has sent: its last call sign still owed */
    t->hold = 0;                                  /* a new table: the frequency was listened to already */
    t->region = region; t->stay = stay;           /* in the same range: a guest waits there first */
    t->moved_at = slot;
    t->scan_at = slot + 8u; t->scanned = MJT_NREG;
    t->old_table = old;
}

void mjt_new_table(mjt *t) { if (t->host) t->closing = 1; }

void mjt_go(mjt *t, int again)
{
    if (t->hold != 2) return;
    t->hold = again ? 1 : 0;
    t->hold_n = 0;
    t->stay = (uint8_t)!again;
    t->hold_at = 0xFFFFFFFFu;
    t->n_other = 0;
}

/* another table heard on this frequency */
static void note_other(mjt *t, uint16_t table, const char *call, size_t l)
{
    if (table) t->other_table = table;
    if (call && l <= MJT_CALL) { memcpy(t->other_call, call, l); t->other_call[l] = 0; }
    t->other_slot = t->slot;
    if (t->n_other < 0xFFFF) t->n_other++;
}

/* a table heard calling (its rules line or its CQ, paired by the host's call sign hash) */
static int cand_of(mjt *t, uint16_t table, uint16_t hash)
{
    int i;
    for (i = 0; i < t->ncand; i++)
        if ((table && t->cand_table[i] == table) || (!t->cand_table[i] && t->cand_hash[i] == hash) ||
            (!table && t->cand_hash[i] == hash)) break;
    if (i == t->ncand) {
        if (i == 4) return -1;
        t->cand_table[i] = 0; t->cand_hash[i] = hash; t->cand_call[i][0] = 0;
        t->ncand++;
    }
    if (table) { t->cand_table[i] = table; t->cand_hash[i] = hash; }
    t->cand_region[i] = t->region;
    return i;
}

static void join_table(mjt *t, uint16_t table, uint16_t hash)
{
    int i;
    t->table = table;
    t->host_hash = hash;
    for (i = 0; i < t->ncand; i++)                 /* its host's call sign, from its CQ; its slot numbers */
        if (t->cand_table[i] == table) {
            if (t->cand_call[i][0]) memcpy(t->calls[0], t->cand_call[i], sizeof t->calls[0]);
            t->adj = t->cand_adj[i];
        }
    t->host_slot = t->slot;
    if (t->watch) return;                          /* an onlooker waits for the table line */
    t->state = MJT_JOINING;
    t->join_at = t->slot + 1 + rnd(t) % 4;
    t->join_o = (uint8_t)(1 + rnd(t) % 3);
    t->join_text_sent = 0;
}

void mjt_pick(mjt *t, int i)
{
    if (i < 0 || i >= t->ncand || !t->cand_table[i] || (t->state != MJT_IDLE && t->state != MJT_JOINING)) return;
    t->picked = 1;
    if (t->watch) t->state = MJT_IDLE;
    t->region = t->cand_region[i];
    join_table(t, t->cand_table[i], t->cand_hash[i]);
}

/* a guest or an onlooker without a table: 2 slots in each range (4 where a call was heard half: its
 * rules line and CQ come by turns), and when all were heard (a JOIN sent puts me on its host's list: the
 * other tables first) the only table calling is mine; two or more: its person picks (mjt_pick) */
static void look(mjt *t)
{
    int i, k = -1, n = 0;
    if (t->scan_at == 0xFFFFFFFFu) t->scan_at = t->slot;
    /* (an onlooker that heard a CQ waits for the rules line there, 12 slots: the table's line comes once) */
    if ((int32_t)(t->slot - t->scan_at) >= (t->scan_more ? (t->watch ? 12 : 4) : 2)) {
        if (t->scanned < 255) t->scanned++;
        t->region = (uint8_t)((t->region + 1u) % MJT_NREG);
        t->scan_at = t->slot;
        t->scan_more = 0;
    }
    if (t->scanned < MJT_NREG) return;
    for (i = 0; i < t->ncand; i++) if (t->cand_table[i]) { k = i; n++; }
    if (n != 1 || (t->ncand > 1 && t->scanned < 2 * MJT_NREG)) return;
    t->region = t->cand_region[k];
    join_table(t, t->cand_table[k], t->cand_hash[k]);
}

/* nobody of my table heard for long (it went to another range and I missed that): 5 slots in each
 * range by turns. 1: looking in another one (silent there) */
static int lost(mjt *t)
{
    uint32_t since = t->slot - t->host_slot;
    if (t->host || !t->table || t->state >= MJT_OVER || since < MJT_LOST) return 0;
    if ((t->state == MJT_IDLE || t->state == MJT_JOINING) && since >= 3 * MJT_LOST) { restart(t, 0); return 1; }   /* gone */
    if (since == MJT_LOST) { t->n_lost++; t->home = t->region; }
    /* 5 slots in each range by turns; in the one I was in as ever (asking: the host may only be silent,
     * the game over or its person thinking), in the others silent */
    if (since > MJT_LOST && (since - MJT_LOST) % 5 == 0) t->region = (uint8_t)((t->region + 1u) % MJT_NREG);
    return t->region != t->home;
}

/* the host: another table in my range again and again: this table goes to another one, said 3 times (the
 * guests follow; one that missed it looks for me). Of two tables the one with the higher number goes, so
 * that not both do; the other after a while, should that one not hear me */
static void maybe_move(mjt *t)
{
    if (t->slot - t->other_slot > 16u) t->bother = 0;
    if (!t->host || t->hold || t->stay || t->move_to != NONE || t->state < MJT_RECRUIT || t->state > MJT_PLAY ||
        t->slot - t->moved_at < 24u || t->bother < 3 ||
        !((t->other_table && t->other_table < t->table) || t->bother >= 10)) return;
    t->move_to = (uint8_t)((t->region + 1u + rnd(t) % (MJT_NREG - 1u)) % MJT_NREG);
    t->move_left = 3;
}

/* my call sign and the table's number: "JA1AAA MJ-140", a free text (13 characters at most: else "X MJ";
 * "X MJ140" was packed as two call signs, the second a hash: "X <...>" heard, 2026-12-22) */
static int id_text(mjt *t, char text[40], int *is_text)
{
    size_t l = strlen(t->call);
    int d = t->table >= 1000 ? 4 : t->table >= 100 ? 3 : t->table >= 10 ? 2 : 1;
    memcpy(text, t->call, l); memcpy(text + l, " MJ", 4);
    if (t->table && l + 4 + (size_t)d <= 13) {
        unsigned v = t->table;
        text[l + 3] = '-';
        text[l + 4 + d] = 0;
        while (d--) { text[l + 4 + d] = (char)('0' + v % 10); v /= 10; }
    }
    *is_text = 1; t->n_tx++;
    t->id_slot = t->slot;
    return 1;
}

/* setting up: the first commitment or half missing (what -1: none) */
static void setup_missing(const mjt *t, int *what, int *whom, int *seq)
{
    uint8_t all = (uint8_t)((1u << t->nst) - 1u);
    int o;
    for (o = 0; o < t->nst && *what < 0; o++)
        if (!(t->have_commit >> o & 1)) { *what = W_COMMIT; *whom = o; }
    for (o = 0; o < t->nst && *what < 0 && t->have_commit == all; o++)
        if (!(t->have_reveal[0] >> o & 1)) { *what = W_REVEAL; *whom = o; *seq = 0; }
        else if (!(t->have_reveal[1] >> o & 1)) { *what = W_REVEAL; *whom = o; *seq = 1; }
}

static void request(mjt *t, mjf_msg *m, int what, int whom, int seq)
{
    common(t, m, K_RESEND, me_seat_or_order(t), seq);
    mjf_put(m, 22, 2, (uint32_t)what);
    mjf_put(m, 24, 2, (uint32_t)whom);
    mjf_put(m, 26, 6, t->have & 63u);
    t->quiet = 0;
    t->n_req++; t->n_tx++;
}

/* a station's THINK heard lately (within a round of slots and one) */
static int think_recent(const mjt *t) { return t->think_run && t->slot - t->think_slot <= (uint32_t)t->nst + 1u; }

/* an onlooker: asks for what it missed on its own tone, in any slot
 * but not often (each ask makes one station send again, and the onlooker deaf in that slot); its
 * call sign before its first message, then as a station's while it follows, and at the game's end */
static int watch_send(mjt *t, uint32_t slot, mjf_msg *m, char text[40], int *is_text, float *hz)
{
    int what = -1, whom = 0, seq = 0;
    uint32_t since = slot - t->id_slot;
    *hz = MJT_HZ(t->region, 4);
    if ((int32_t)(slot - t->w_next) < 0) return 0;
    if (t->state == MJT_OVER) {
        if (!t->w_tx || t->end_id) return 0;
        t->end_id = 1;
        t->w_next = slot + 1;
        return id_text(t, text, is_text);
    }
    if (t->state != MJT_SETUP && t->state != MJT_PLAY) return 0;
    if (t->w_tx && (since >= MJT_ID_LATE || (since >= MJT_ID_EVERY && t->quiet >= QUIET_ASK))) {
        t->w_next = slot + 1;                     /* still following: identified as the stations are */
        return id_text(t, text, is_text);
    }
    if (t->state == MJT_SETUP) {
        if (t->quiet >= QUIET_WATCH || t->w_behind) setup_missing(t, &what, &whom, &seq);
    } else if (t->pend_ok || t->w_behind ||
               (t->quiet >= 2 * QUIET_WATCH && !(think_recent(t) && t->have == t->think_have))) {
        what = W_ENTRY; seq = t->have;            /* the next entry: its sender sends it again, and so does */
        whom = t->w_rot++ % (t->nst ? t->nst : 1);   /* the station of order whom (one after another: with */
                                                  /* two stations its sender often sends in every slot, deaf) */
    }
    if (what < 0) return 0;
    if (!t->w_tx || since >= MJT_ID_EVERY) {      /* my call sign first; the request in a later slot */
        t->w_tx = 1;
        t->w_next = slot + 1;
        return id_text(t, text, is_text);
    }
    /* the answer comes in the next slot (not deaf then); behind: again after it, else after 3-6 slots */
    /* (two onlookers on one tone: seldom in one slot) */
    t->w_next = slot + ((t->pend_ok || t->w_behind) ? 2 + rnd(t) % 2 : 3 + rnd(t) % 4);
    request(t, m, what, whom, seq);
    if (what == W_ENTRY) mjf_put(m, 32, 1, 1);   /* an onlooker's: the order whom answers too */
    t->w_behind = 0;
    return 1;
}

static int send1(mjt *t, uint32_t slot, mjf_msg *m, char text[40], int *is_text, float *hz);
int mjt_send(mjt *t, uint32_t slot, mjf_msg *m, char text[40], int *is_text, float *hz)
{
    int r = send1(t, slot, m, text, is_text, hz);
    /* the host's table line and rules line carry its slot number mod 12 (2, 3 and 4 stations) */
    if (r == 1 && !*is_text && t->host && (mjf_get(m, 10, 4) == K_TABLE || mjf_get(m, 10, 4) == K_RULES) &&
        mjf_get(m, 0, 10) == t->table) mjf_put(m, 16, 6, slot % 12u);
    return r;
}

static int send1(mjt *t, uint32_t slot, mjf_msg *m, char text[40], int *is_text, float *hz)
{
    int own;
    t->slot = slot;
    *is_text = 0;
    if (t->move_to != NONE && !t->move_left) {    /* the table goes now */
        t->region = t->move_to;
        t->move_to = NONE;
        t->moved_at = t->host_slot = slot;
        t->bother = 0;
        t->n_other = 0;
        t->n_move++;
    }
    if (t->state == MJT_PLAY) advance(t);         /* a choice made since the last slot */
    if (lost(t)) {                                /* (my call sign is not left out for it) */
        if ((t->state == MJT_SETUP || t->state == MJT_PLAY) && slot - t->id_slot >= MJT_ID_LATE && (!t->watch || t->w_tx)) {
            *hz = MJT_HZ(t->region, t->watch ? 4 : t->order & 3);
            return id_text(t, text, is_text);
        }
        return 0;
    }
    if (!t->host && t->state == MJT_IDLE && !t->table) look(t);
    if (t->watch) return watch_send(t, slot, m, text, is_text, hz);
    maybe_move(t);
    *hz = MJT_HZ(t->region, t->order & 3);
    if (t->closing) {                             /* the host closes the table: said now and 4 times more */
        common(t, m, K_PAUSE, 0, 0);              /* while calling (a guest that missed it would wait for ever) */
        mjf_put(m, 22, 3, MJT_CLOSE);
        restart(t, 1);
        t->close_left = 4;
        t->n_tx++;
        return 1;
    }   /* a station's tone is its order's, from setting up to the end
                                               * (by seat in play collided with orders still setting up: tried) */
    if (t->move_to != NONE && t->move_left) {     /* the host: the range the table goes to */
        common(t, m, K_PAUSE, 0, 0);
        mjf_put(m, 22, 3, MJT_MOVE);
        mjf_put(m, 25, 2, t->move_to);
        t->move_left--;
        t->n_tx++;
        return 1;
    }
    own = t->nst && (slot + t->adj) % t->nst == t->order;
    if (t->state == MJT_SETUP || t->state == MJT_PLAY) {   /* identification, before anything else */
        uint32_t since = slot - t->id_slot;
        /* the record waits on my entry (ACT, DECIDE: not an answer, sent with the others' answers) */
        int waits_on_me = t->state == MJT_PLAY && !t->out_again &&
                          (t->nout ? (mjf_get(&t->out[0], 10, 4) == K_ACT || mjf_get(&t->out[0], 10, 4) == K_DECIDE)
                                   : (t->g->phase == MJ_PH_TURN && t->g->turn == t->seat));
        if (since >= MJT_ID_LATE || (since >= MJT_ID_EVERY && own) || (since >= MJT_ID_SOON && waits_on_me))
            return id_text(t, text, is_text);
    }
    if (t->out_again) { *m = t->again_msg; t->out_again = 0; t->n_again++; t->n_tx++; return 1; }
    if (t->nout) {
        *m = t->out[0];
        memmove(t->out, t->out + 1, (size_t)(t->nout - 1) * sizeof t->out[0]);
        t->nout--;
        t->n_tx++;
        return 1;
    }
    switch (t->state) {
    case MJT_RECRUIT:
        if (t->hold) {                             /* listening before calling: 4 slots (30 s) in a range; */
            if (t->hold_at == 0xFFFFFFFFu) t->hold_at = slot;
            if (t->hold == 1 && t->n_other) {      /* taken: the next one */
                if (++t->hold_n >= MJT_NREG) t->hold = 2;
                else { t->region = (uint8_t)((t->region + 1u) % MJT_NREG); t->n_other = 0; t->hold_at = slot; }
            } else if (t->hold == 1 && slot - t->hold_at >= 4) t->hold = 0;
            if (t->hold) return 0;
            *hz = MJT_HZ(t->region, 0);
        }
        if (!t->call_at) t->call_at = slot | 1u;
        /* (full: begun by itself, but not in the first 8 slots of calling: a station looking through the
         * ranges, an onlooker too, needs a round to hear the call) */
        if (t->want_nst && t->nst >= t->want_nst && slot - t->call_at >= 8u) { mjt_start_now(t); return send1(t, slot, m, text, is_text, hz); }
        /* a round of calling in four left out, by chance: two hosts that began together in one range call
         * in the same slots and never hear each other (seen: both called for ever, no guest heard either) */
        if (slot % 4 == 0) t->call_skip = (uint8_t)(rnd(t) % 4 == 0 && !t->close_left);
        if (t->call_skip) return 0;
        if (slot % 4 == 0) {                       /* the call: the standard message anybody can read */
            size_t l = strlen(t->call);
            memcpy(text, "CQ MJ ", 6); memcpy(text + 6, t->call, l + 1);
            *is_text = 1; t->n_tx++;
            t->id_slot = slot;
            return 1;
        }
        if (slot % 4 != 0 && t->close_left) {     /* the old table: closed, in odd and even slots (a guest */
                                                   /* asking in its own slots hears only the others) */
            memset(m, 0, sizeof *m);
            mjf_common(m, t->old_table, K_PAUSE, 0, 0);
            mjf_put(m, 22, 3, MJT_CLOSE);
            t->close_left--; t->n_tx++;
            return 1;
        }
        if (slot % 4 == 2) {                       /* the table's number and rules */
            rules_msg(t, m);
            t->n_tx++;
            return 1;
        }
        return 0;
    case MJT_JOINING:
        if (slot < t->join_at) return 0;
        /* a calling host sends in its even slots (CQ, rules line) and hears nothing then: mine in its odd
         * ones (seen: the JOIN fell on its sending again and again, no table for minutes) */
        if (!t->formed && !((slot + t->adj) & 1u)) return 0;
        *hz = MJT_HZ(t->region, t->formed ? 4 : t->join_o);   /* (the stations' tones are busy once it plays) */
        if (!t->join_text_sent) {                  /* my call sign in a free text anybody can read */
            size_t l = strlen(t->call);
            (void)l;
            t->join_text_sent = 1;
            return id_text(t, text, is_text);
        }
        if (t->formed && ++t->formed > 7) {        /* the table plays and its line never showed me (asked 6 times
                                                    * more: at it, its host says the line again): not at it */
            t->state = MJT_IDLE; t->table = 0; t->host_hash = 0; t->ncand = t->picked = 0;
            t->scan_at = slot; t->scanned = 0; t->formed = 0;
            return 0;
        }
        common(t, m, K_JOIN, 0, 0);
        mjf_put(m, 22, 12, call_hash(t->call));
        mjf_put(m, 34, 16, t->tag);
        mjf_put(m, 50, 21, t->rules24 >> 3);
        t->join_text_sent = 0;
        t->join_at = slot + 6 + rnd(t) % 6;        /* again later, until the table line shows me */
        t->n_tx++;
        return 1;
    default: break;
    }
    if (t->state == MJT_OVER && own && !t->end_id) {   /* the end of the contact: identification once more */
        t->end_id = 1;
        return id_text(t, text, is_text);
    }
    if (t->state == MJT_SETUP && own) {
        uint8_t all = (uint8_t)((1u << t->nst) - 1u);
        if (!t->sent_commit) {
            uint8_t c[7];
            commitment(t, t->order, t->mine, c);
            common(t, m, K_COMMIT, t->order, 0);
            put49(m, 22, c);
            memcpy(t->commit[t->order], c, 7);
            t->have_commit |= (uint8_t)(1 << t->order);
            t->sent_commit = 1; t->n_tx++;
            setup_check(t);
            return 1;
        }
        if (t->have_commit == all && t->sent_reveal < 2) {
            int p = t->sent_reveal++;
            common(t, m, K_REVEAL, t->order, p);
            put49(m, 22, t->mine[p]);
            memcpy(t->reveal[t->order][p], t->mine[p], 7);
            t->have_reveal[p] |= (uint8_t)(1 << t->order);
            t->n_tx++;
            setup_check(t);
            return 1;
        }
    }
    if (t->state == MJT_PLAY && own && t->thinking && t->quiet >= 1) {   /* my person thinks: said, with my record */
        common(t, m, K_PAUSE, t->seat, t->have);
        mjf_put(m, 22, 3, MJT_THINK);
        mjf_put(m, 33, 16, t->have);
        mjf_put(m, 49, 22, top(t->chain, 22));
        t->n_think++; t->n_tx++;
        return 1;
    }
    /* another's person thinks (heard twice) and my record is as long as its: the last 4 entries again, one in each
     * of my slots, for any station or onlooker that missed one (before the asking: nobody has what I would ask) */
    if (t->state == MJT_PLAY && own && !t->thinking && think_recent(t) && t->think_run >= 2 && t->have &&
        (uint16_t)(t->have - t->think_have) < 32u) {
        uint32_t back = t->relay_k++ % (t->have < 4 ? t->have : 4u);
        *m = t->log[(t->have - 1u - back) % MJT_LOG];
        t->n_relay++; t->n_tx++;
        return 1;
    }
    /* asking: only in my own slot (asking in any slot keeps the askers deaf to the answers: tried) */
    if (own && t->quiet >= QUIET_ASK && (t->state == MJT_SETUP || t->state == MJT_PLAY)) {
        int what = -1, whom = 0, seq = 0;
        /* the stations' slot numbers are their own: two may hold one slot for theirs and ask each other in
         * it for ever, both deaf (seen: a table never set up). After an ask, the next one or not, by chance */
        if (t->ask_skip) { t->ask_skip = 0; return 0; }
        t->ask_skip = (uint8_t)(rnd(t) & 1u);
        if (t->state == MJT_SETUP) setup_missing(t, &what, &whom, &seq);
        else {
            mj_game *g = t->g;
            if (g->phase == MJ_PH_TURN) { what = W_ENTRY; whom = g->turn; seq = t->have; }
            else if (g->phase == MJ_PH_CALL) {
                int d = g->last_from, dec = decider(t, d), s;
                seq = t->have;
                if (dec == t->seat) {
                    for (s = 1; s < 4 && what < 0; s++) {
                        int q = (d + s) & 3;
                        if (!(t->ans_got >> q & 1)) { what = W_ANSWER; whom = q; }
                    }
                } else { what = W_ENTRY; whom = dec; }
            }
        }
        /* a person thinks and my record is as long as its: nobody has what I would ask for (its answer, the
         * entry after) -- the last entries sent again instead, for any station (or onlooker) that missed one */
        if (what >= 0 && t->state == MJT_PLAY && think_recent(t) && (uint16_t)(t->have - t->think_have) < 32u &&
            (what == W_ENTRY || whom == t->think_seat)) what = -1;
        if (what < 0) t->ask_skip = 0;
        /* the host, a commitment missing: the table line by turns with the asking (a station that gave the
         * table up looks through the ranges and comes back on hearing itself in the line) */
        if (what == W_COMMIT && t->host && t->state == MJT_SETUP && (t->ask_alt ^= 1)) {
            int k;
            common(t, m, K_TABLE, 0, 0);
            for (k = 0; k < 4; k++) mjf_put(m, 22 + 12 * k, 12, t->id[k]);
            t->quiet = 0;
            t->n_tx++;
            return 1;
        }
        if (what >= 0) {
            request(t, m, what, whom, seq);
            if (what == W_ENTRY && t->state == MJT_PLAY && think_recent(t)) {   /* behind a thinking station's */
                mjf_put(m, 24, 2, t->order_of[t->think_seat & 3] & 3u);           /* record: it answers too (it */
                mjf_put(m, 32, 1, 1);                                              /* is seldom on the air) */
            }
            return 1;
        }
    }
    return 0;
}

/* ---- receiving ---- */
static void got_entry(mjt *t, const mjf_msg *m, int kind)
{
    uint32_t seq = mjf_get(m, 16, 6), seat = mjf_get(m, 14, 2);
    mjf_msg c = *m;
    int cp = chk_pos_of(kind);
    uint32_t chk = mjf_get(m, cp, 14);
    mj_game *g = t->g;
    if (seq != (t->have & 63u)) {
        uint32_t ahead = (seq - t->have) & 63u;
        if (ahead >= 1 && ahead <= MJT_PEND) {     /* a later one: kept until the ones before it come */
            t->pend[ahead - 1] = *m;
            t->pend_seq[ahead - 1] = (uint8_t)seq;
            t->pend_ok |= (uint16_t)(1u << (ahead - 1));
        } else if (t->watch && ahead < 32) {       /* an onlooker: behind; too far (the others no longer keep it): lost */
            t->w_behind = 1;
            if (ahead >= MJT_WATCH_FAR) {
                if (!t->why) t->why = 7;
                t->state = MJT_BAD;
                emit(t, MJT_E_WATCH_LOST, -1, 0);
            }
        } else t->n_dup++;
        return;
    }
    if (kind == K_ACT) {
        mj_action a;
        if (g->phase != MJ_PH_TURN || g->turn != seat) { t->n_dup++; return; }
        a.type = (uint8_t)mjf_get(m, 22, 4); a.tile = (uint8_t)mjf_get(m, 26, 8);
        a.t1 = (uint8_t)mjf_get(m, 34, 8); a.t2 = (uint8_t)mjf_get(m, 42, 8);
        emit(t, MJT_E_ACTION, (int)seat, &a);
        if (apply_act(t, &a, (int)seat)) { if (!t->why) t->why = 5; t->state = MJT_BAD; t->n_bad++; return; }
    } else {
        if (g->phase != MJ_PH_CALL || decider(t, g->last_from) != (int)seat) { t->n_dup++; return; }
        if (apply_decide(t, m)) { if (!t->why) t->why = 6; t->state = MJT_BAD; t->n_bad++; return; }
    }
    add_entry(t, &c, kind);
    if (mjf_get(&c, cp, 14) != chk) t->n_chk_bad++;
    t->quiet = 0;
    advance(t);
    {   /* the kept later ones, now in place? (each keeps its number; slots shift by one) */
        int i, k;
        for (k = 0; k < MJT_PEND; k++) {
            for (i = 0; i < MJT_PEND; i++)
                if ((t->pend_ok >> i & 1) && t->pend_seq[i] == (t->have & 63u)) {
                    mjf_msg e = t->pend[i];
                    t->pend_ok &= (uint16_t)~(1u << i);
                    got_entry(t, &e, (int)mjf_get(&e, 10, 4));
                    return;
                }
        }
        for (i = 0; i < MJT_PEND; i++)                   /* drop the ones now behind */
            if ((t->pend_ok >> i & 1) && ((t->pend_seq[i] - t->have) & 63u) > MJT_PEND) t->pend_ok &= (uint16_t)~(1u << i);
    }
}

static void got_answer(mjt *t, const mjf_msg *m)
{
    uint32_t seq = mjf_get(m, 16, 6), s = mjf_get(m, 14, 2);
    if (t->state != MJT_PLAY || t->g->phase != MJ_PH_CALL || seq != (t->have & 63u)) return;
    answers_reset(t);
    if (t->ans_got >> s & 1) { t->n_dup++; return; }
    t->ans[s].type = (uint8_t)mjf_get(m, 22, 4);
    t->ans[s].t1 = (uint8_t)mjf_get(m, 26, 8);
    t->ans[s].t2 = (uint8_t)mjf_get(m, 34, 8);
    t->ans[s].tile = t->g->last_tile;
    t->ans_got |= (uint8_t)(1 << s);
    t->quiet = 0;
    advance(t);
}

static void got_request(mjt *t, const mjf_msg *m)
{
    uint32_t what = mjf_get(m, 22, 2), whom = mjf_get(m, 24, 2), seq = mjf_get(m, 16, 6), help = mjf_get(m, 32, 1);
    int i;
    if (what == W_ENTRY && t->state >= MJT_PLAY) {
        /* stations are never far apart: the 6-bit number means one of my last 32 entries, or one
         * I do not have yet (the asker is ahead of me); never the one 64 back with the same number */
        for (i = (int)t->have - 1; i >= 0 && i > (int)t->have - 32; i--)
            if (((uint32_t)i & 63u) == seq) {
                const mjf_msg *e = &t->log[i % MJT_LOG];
                if (mjf_get(e, 14, 2) == t->seat || (help && whom == t->order)) { t->again_msg = *e; t->out_again = 1; }
                break;
            }
    } else if (what == W_ANSWER && t->state == MJT_PLAY && whom == t->seat && t->my_ans_for_valid &&
               t->ans_for == t->have && (t->ans_for & 63u) == seq) {   /* (not my answer of 64 entries ago, I being
                                                                        * one entry behind: seen, the record broke) */
        t->again_msg = t->my_ans; t->out_again = 1;
    } else if (what == W_COMMIT && whom == t->order && t->sent_commit && t->state >= MJT_SETUP) {
        common(t, &t->again_msg, K_COMMIT, t->order, 0);
        put49(&t->again_msg, 22, t->commit[t->order]);
        t->out_again = 1;
    } else if (what == W_REVEAL && whom == t->order && t->sent_reveal > seq && t->state >= MJT_SETUP) {
        common(t, &t->again_msg, K_REVEAL, t->order, (int)seq);
        put49(&t->again_msg, 22, t->reveal[t->order][seq & 1]);
        t->out_again = 1;
    }
}

/* a call sign out of a free text: "CQ MJ X" (the host's: order 0) or "X MJ" (on the tone of order o) */
static int heard_text(mjt *t, const char *s, float hz)
{
    const char *c = s;
    size_t l, k;
    int o = -1;
    if (!strncmp(s, "CQ MJ ", 6)) {
        c = s + 6; l = strlen(c); o = 0;
        if (l == 0 || l > MJT_CALL || !strcmp(c, t->call)) return 0;
        if (!t->host && t->state == MJT_IDLE && !t->table) {   /* a table calling: its host */
            int i = cand_of(t, 0, call_hash(c));
            if (i >= 0) { memcpy(t->cand_call[i], c, l + 1); if (!t->cand_table[i]) t->scan_more = 1; }
        }
        if (t->host || (t->host_hash && call_hash(c) != t->host_hash)) {   /* another table's host */
            note_other(t, 0, c, l);
            return 0;
        }
        if (!t->host_hash) return 0;              /* no table chosen yet: kept with the tables heard */
        t->host_slot = t->slot;
        /* my host calls again while I am at its table: it closed it (and I missed that): listen anew */
        if (!t->host && (t->state == MJT_SETUP || t->state == MJT_PLAY || t->state == MJT_OVER) &&
            t->calls[0][0] && !strcmp(c, t->calls[0])) return 2;
    }
    else {
        unsigned num = 0;
        size_t e, s_dash = 0;
        l = strlen(s);
        for (e = l; e > 0 && s[e - 1] >= '0' && s[e - 1] <= '9' && l - e < 4; e--) ;   /* "X MJ-140": the table */
        for (k = e; k < l; k++) num = num * 10u + (unsigned)(s[k] - '0');
        if (e < l) { if (e < 1 || s[e - 1] != '-') return 0; s_dash = 1; }
        if (e - s_dash < 4 || strncmp(s + e - s_dash - 3, " MJ", 3)) return 0;
        if (e < l && num != t->table) {           /* another table's */
            if (t->table) note_other(t, (uint16_t)num, s, e - s_dash - 3);
            return 0;
        }
        l = e - s_dash - 3;
        if (t->state != MJT_SETUP && t->state != MJT_PLAY && t->state != MJT_OVER) return 0;   /* tones by order: known from the table line */
        for (k = 0; k < t->nst && k < 4; k++)
            if (hz > MJT_HZ(t->region, k) - 40.0f && hz < MJT_HZ(t->region, k) + 40.0f) o = (int)k;
        if (e < l) t->host_slot = t->slot;        /* my table's number: it is here */
    }
    if (o < 0 || o == t->order || l == 0 || l > MJT_CALL) return 0;
    for (k = 0; k < l; k++)
        if (!((c[k] >= 'A' && c[k] <= 'Z') || (c[k] >= '0' && c[k] <= '9') || c[k] == '/')) return 0;
    memcpy(t->calls[o], c, l);
    t->calls[o][l] = 0;
    return 1;
}

void mjt_heard(mjt *t, const mjf_msg *ms, const float *m_hz, int n, const char *const *texts, const float *text_hz, int ntext)
{
    int i, o, id = 0;
    uint16_t others = t->n_other;
    for (i = 0; i < ntext; i++) id |= heard_text(t, texts[i], text_hz ? text_hz[i] : 0.0f);
    if (id & 2) { restart(t, 0); emit(t, MJT_E_ABORT, 'N', 0); return; }
    if (t->host && t->hold == 1 && n + ntext && t->n_other == others) note_other(t, 0, 0, 0);   /* anybody at all there */
    if (!t->host && t->state == MJT_IDLE && !t->table && n + ntext) t->scan_more = 1;   /* somebody here: longer */
    t->quiet++;
    if (id && (t->state == MJT_SETUP || t->state == MJT_PLAY)) t->quiet = 0;   /* a station identified: it was not lost, just busy */
    for (i = 0; i < n; i++) {
        const mjf_msg *m = &ms[i];
        uint32_t table = mjf_get(m, 0, 10), kind = mjf_get(m, 10, 4), seat = mjf_get(m, 14, 2);
        t->n_rx++;
        if (kind == K_RULES && t->state == MJT_IDLE && !t->host && !t->table) {   /* a table calling */
            if (mjf_get(m, 22, 24) == t->rules24) {                  /* (not with other rules) */
                int k = cand_of(t, (uint16_t)table, (uint16_t)mjf_get(m, 56, 12));
                if (k >= 0 && !t->cand_call[k][0]) t->scan_more = 1;
                if (k >= 0) t->cand_adj[k] = (uint8_t)((mjf_get(m, 16, 6) + 12u - t->slot % 12u) % 12u);
                /* an onlooker stays with the first table heard (its table line comes once, soon: gone to
                 * the other ranges meanwhile it missed it and could not follow) */
                if (k >= 0 && t->watch) join_table(t, t->cand_table[k], t->cand_hash[k]);
            }
            continue;
        }
        /* a table line with me in it while I look for a table (I gave it up: its line and my asking were
         * lost many times; the table waits for me): at it again */
        if (kind == K_TABLE && !t->host && !t->watch && t->state == MJT_IDLE && !t->table) {
            for (o = 0; o < 4 && mjf_get(m, 22 + 12 * o, 12) != t->myid; o++) ;
            if (o < 4) t->table = (uint16_t)table;
        }
        if (t->host && t->hold && table == t->table) {            /* my number, before I called: another's */
            note_other(t, (uint16_t)table, 0, 0);
            do t->table = (uint16_t)(1 + rnd(t) % 1023); while (t->table == table);
            continue;
        }
        if (table != t->table) {                                     /* another table on this frequency */
            if (t->table && table != t->old_table && kind <= K_PAUSE) note_other(t, (uint16_t)table, 0, 0);
            continue;
        }
        t->host_slot = t->slot;                   /* my table is here (anybody of it: had it gone, all would be) */
        if (!t->host && (kind == K_TABLE || kind == K_RULES) && mjf_get(m, 16, 6) < 12u)   /* its slot number */
            t->adj = (uint8_t)((mjf_get(m, 16, 6) + 12u - t->slot % 12u) % 12u);
        if (t->state == MJT_JOINING && !t->formed && kind >= K_COMMIT && kind <= K_DECIDE) t->formed = 1;
        switch (kind) {
        case K_JOIN:
            if (t->host && (t->state == MJT_RECRUIT || t->state == MJT_SETUP) && mjf_get(m, 50, 21) == (t->rules24 >> 3)) {
                uint16_t id = station_id((uint16_t)mjf_get(m, 22, 12), (uint16_t)mjf_get(m, 34, 16));
                for (o = 0; o < t->nst && t->id[o] != id; o++) ;
                if (o < t->nst) {                  /* at the table already: it missed the table line */
                    if (t->state == MJT_SETUP) {
                        int k;
                        common(t, &t->again_msg, K_TABLE, 0, 0);
                        for (k = 0; k < 4; k++) mjf_put(&t->again_msg, 22 + 12 * k, 12, t->id[k]);
                        t->out_again = 1;
                    }
                }
                else if (t->state == MJT_RECRUIT && t->nst < 4) t->id[t->nst++] = id;
            }
            break;
        case K_TABLE:
            if (!t->host && (t->state == MJT_JOINING || t->state == MJT_IDLE)) {
                int k = 0;
                for (o = 0; o < 4; o++) { t->id[o] = (uint16_t)mjf_get(m, 22 + 12 * o, 12); if (t->id[o]) k = o + 1; }
                for (o = 0; o < k && t->id[o] != t->myid; o++) ;
                if (t->watch) o = NONE;                                    /* an onlooker: follows the table */
                else if (o == k) {                                         /* not at this table: another one */
                    t->state = MJT_IDLE; t->table = 0; t->host_hash = 0; t->ncand = t->picked = 0;
                    t->scan_at = t->slot; t->scanned = 0; t->formed = 0;
                    break;
                }
                t->order = (uint8_t)o;
                t->nst = (uint8_t)k;
                t->state = MJT_SETUP;
                t->id_slot = t->slot - MJT_ID_EVERY;
                t->quiet = 0;
                if (!t->watch) my_random(t, t->mine);
            }
            break;
        case K_COMMIT:
            if (t->state == MJT_SETUP && seat < t->nst && !(t->have_commit >> seat & 1)) {
                get49(m, 22, t->commit[seat]);
                t->have_commit |= (uint8_t)(1 << seat);
                t->quiet = 0;
                setup_check(t);
            }
            break;
        case K_REVEAL: {
            uint32_t p = mjf_get(m, 16, 6) & 1u;
            if (t->state == MJT_SETUP && seat < t->nst && !(t->have_reveal[p] >> seat & 1)) {
                get49(m, 22, t->reveal[seat][p]);
                t->have_reveal[p] |= (uint8_t)(1 << seat);
                t->quiet = 0;
                setup_check(t);
            }
            break;
        }
        case K_ACT: case K_DECIDE:
            if (t->state == MJT_PLAY) got_entry(t, m, (int)kind);
            else if (t->watch && t->state == MJT_SETUP) t->w_behind = 1;   /* play began: setting up asked for */
            else if (t->watch && t->state != MJT_BAD && t->state != MJT_OVER) {   /* the table line missed: cannot follow */
                if (!t->why) t->why = 7;
                t->state = MJT_BAD;
                emit(t, MJT_E_WATCH_LOST, -1, 0);
            }
            break;
        case K_ANSWER:
            if (t->watch && t->state == MJT_PLAY && ((mjf_get(m, 16, 6) - t->have) & 63u) - 1u < 31u) t->w_behind = 1;
            got_answer(t, m);
            break;
        case K_RESEND:
            if (!t->watch) got_request(t, m);
            break;
        case K_PAUSE:
            if (mjf_get(m, 22, 3) == MJT_THINK && t->state == MJT_PLAY) {   /* a person thinks: its record */
                uint16_t h = (uint16_t)mjf_get(m, 33, 16);
                if (t->think_run && t->think_seat == seat && t->think_have == h) { if (t->think_run < 255) t->think_run++; }
                else { t->think_run = 1; t->think_seat = (uint8_t)seat; t->think_have = h; }
                t->think_slot = t->slot;
                if (h == t->have) {                        /* the same record: nothing lost, nothing to ask */
                    t->quiet = 0;
                    if (mjf_get(m, 49, 22) != top(t->chain, 22)) t->n_chain_diff++;
                } else if ((uint16_t)(h - t->have) < 32u) { /* behind: ask now */
                    if (t->watch) t->w_behind = 1; else if (t->quiet < QUIET_ASK) t->quiet = QUIET_ASK;
                }
                break;
            }
            if (!t->host && mjf_get(m, 22, 3) == MJT_MOVE && mjf_get(m, 25, 2) < MJT_NREG) {   /* the host moves */
                t->move_to = (uint8_t)mjf_get(m, 25, 2);
                t->move_left = 0;
                break;
            }
            /* the host closed the table: listen for its new one */
            if (!t->host && seat == 0 && mjf_get(m, 22, 3) == MJT_CLOSE && t->state != MJT_IDLE) {
                restart(t, 0);
                emit(t, MJT_E_ABORT, 'N', 0);
                return;
            }
            break;
        default: break;
        }
    }
    if (t->n_other != others && t->bother < 255) t->bother++;
}
