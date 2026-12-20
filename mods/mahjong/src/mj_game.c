/* SPDX-License-Identifier: MIT */
/* The game engine: deal, draw, discard, calls, riichi, wins, draws, the end of the game. */
#include <string.h>
#include "mj.h"

#define DEAD 14
#define LIVE(g) ((int)(g)->live_end - (int)(g)->next)

void mj_rules_default(mj_rules *r)
{
    memset(r, 0, sizeof *r);
    r->east_only = 0;
    r->kuitan = 1;
    r->atozuke = MJ_ATO_SAKI;
    r->kiriage = 0;
    r->kazoe = 1;
    r->double_yakuman = 0;
    r->yakuman_stack = 0;
    r->head_bump = 1;
    r->bust_end = 1;
    r->double_wind_fu = 4;
    r->renchan_tenpai = 1;
    r->sticks_to_top = 1;
    r->start_points = 27000;
    r->return_points = 30000;
    r->uma[0] = 20000; r->uma[1] = 10000; r->uma[2] = -10000; r->uma[3] = -20000;
}

int mj_live_left(const mj_game *g) { return LIVE(g); }

static int is_red(const mj_game *g, int id)
{
    int k = MJ_KIND(id);
    if (k == 4) return (id & 3) < g->rules.red[0];
    if (k == 13) return (id & 3) < g->rules.red[1];
    if (k == 22) return (id & 3) < g->rules.red[2];
    return 0;
}

static int seat_wind(const mj_game *g, int p) { return (p - g->dealer) & 3; }
static uint8_t dora_ind(const mj_game *g, int i) { return MJ_KIND(g->wall[131 - 2 * i]); }
static uint8_t ura_ind(const mj_game *g, int i) { return MJ_KIND(g->wall[130 - 2 * i]); }

static void closed_counts(const mj_game *g, int p, uint8_t c[MJ_NKIND])
{
    int i;
    memset(c, 0, MJ_NKIND);
    for (i = 0; i < g->nhand[p]; i++) c[MJ_KIND(g->hand[p][i])]++;
}

static void own_counts(const mj_game *g, int p, const uint8_t c[MJ_NKIND], uint8_t own[MJ_NKIND])
{
    int i, j;
    memcpy(own, c, MJ_NKIND);
    for (i = 0; i < g->nmeld[p]; i++)
        for (j = 0; j < g->meld[p][i].n; j++) own[MJ_KIND(g->meld[p][i].tiles[j])]++;
}

static int is_menzen(const mj_game *g, int p)
{
    int i;
    for (i = 0; i < g->nmeld[p]; i++) if (g->meld[p][i].type != MJ_M_ANKAN) return 0;
    return 1;
}

static void update_waits(mj_game *g, int p)
{
    uint8_t c[MJ_NKIND], own[MJ_NKIND];
    closed_counts(g, p, c);
    own_counts(g, p, c, own);
    mj_waits(c, own, g->waits[p]);
}

static int has_waits(const uint8_t w[5]) { return w[0] | w[1] | w[2] | w[3] | w[4]; }

static int remove_tile(mj_game *g, int p, int id)
{
    int i;
    for (i = 0; i < g->nhand[p]; i++)
        if (g->hand[p][i] == id) {
            g->hand[p][i] = g->hand[p][--g->nhand[p]];
            return 1;
        }
    return 0;
}

static int furiten(const mj_game *g, int p)
{
    int i;
    if (g->fur_temp[p] || g->fur_riichi[p]) return 1;
    for (i = 0; i < g->nriver[p]; i++)
        if (MJ_WAIT_HAS(g->waits[p], MJ_KIND(g->river[p][i]))) return 1;
    return 0;
}

/* winning context for seat p; extra = the tile not in hand (ron / chankan) or MJ_NONE */
static void win_input(const mj_game *g, int p, int extra, uint16_t flags, mj_win_in *in)
{
    int i, j;
    memset(in, 0, sizeof *in);
    closed_counts(g, p, in->closed);
    for (i = 0; i < g->nhand[p]; i++) in->aka += (uint8_t)is_red(g, g->hand[p][i]);
    if (extra != MJ_NONE) {
        in->closed[MJ_KIND(extra)]++;
        in->aka += (uint8_t)is_red(g, extra);
        in->win = MJ_KIND(extra);
    } else in->win = MJ_KIND(g->drawn);
    in->nmeld = g->nmeld[p];
    for (i = 0; i < g->nmeld[p]; i++) {
        const mj_meld *m = &g->meld[p][i];
        uint8_t lo = 0xFF;
        for (j = 0; j < m->n; j++) {
            if (MJ_KIND(m->tiles[j]) < lo) lo = MJ_KIND(m->tiles[j]);
            in->aka += (uint8_t)is_red(g, m->tiles[j]);
        }
        in->meld[i].type = m->type == MJ_M_KAKAN ? MJ_M_MINKAN : m->type;
        in->meld[i].kind = lo;
    }
    in->seat_wind = (uint8_t)seat_wind(g, p);
    in->round_wind = g->round_wind;
    if (g->riichi[p]) {
        flags |= MJ_W_RIICHI;
        if (g->riichi[p] == 2) flags |= MJ_W_DRIICHI;
        if (g->ippatsu[p]) flags |= MJ_W_IPPATSU;
    }
    in->flags = flags;
    in->ndora = g->ndora;
    in->nura = g->ndora;
    for (i = 0; i < g->ndora; i++) { in->dora_ind[i] = dora_ind(g, i); in->ura_ind[i] = ura_ind(g, i); }
}

/* copies of kind k the seat can see: own hand and melds, every meld, the rivers, dora indicators */
static int visible(const mj_game *g, int p, int k)
{
    int n = 0, q, i, j;
    for (i = 0; i < g->nhand[p]; i++) n += MJ_KIND(g->hand[p][i]) == k;
    for (q = 0; q < 4; q++) {
        for (i = 0; i < g->nmeld[q]; i++)
            for (j = 0; j < g->meld[q][i].n; j++) n += MJ_KIND(g->meld[q][i].tiles[j]) == k;
        for (i = 0; i < g->nriver[q]; i++)
            if (!(g->rflag[q][i] & MJ_RF_CALLED)) n += MJ_KIND(g->river[q][i]) == k;
    }
    for (i = 0; i < g->ndora; i++) n += MJ_KIND(g->wall[131 - 2 * i]) == k;
    return n;
}

/* every wait of the 13-tile hand would also have yaku (no 片和了); dead: a wait whose 4 copies
 * the winner can all see does not count */
static int all_waits_yaku(const mj_game *g, int p, const mj_win_in *in0, int dead)
{
    mj_win_in in = *in0;
    mj_score s;
    int k;
    in.closed[in0->win]--;
    for (k = 0; k < 34; k++) {
        if (in.closed[k] >= 4) continue;
        in.closed[k]++;
        in.win = (uint8_t)k;
        if (mj_agari(in.closed) && !mj_score_hand(&g->rules, &in, &s) && !(dead && visible(g, p, k) >= 4))
            return 0;
        in.closed[k]--;
    }
    return 1;
}

/* 完全先付け A (b): a yaku of the win whose sets all lie in the uncalled part (the closed tiles with
 * the winning tile, and the closed kans). Judged from the closed counts at the win:
 *   yakuhai: 3 of that kind closed, or its closed kan;  sanshoku: the 9 tiles of one rank's three
 *   sequences are all closed;  ittsu: 1..9 of one suit closed;  sanshoku doukou: 3 of one rank in
 *   each suit closed (or closed kans);  sanankou: closed by definition;  shousangen: two dragon
 *   triplets and the third dragon's pair closed;  sankantsu: 3 closed kans.
 * The yaku that take in every set (tanyao, honitsu, chinitsu, chanta, junchan, toitoi, honroutou)
 * always include the first call, so they are judged by (a). */
static int is_yakuhai(const mj_game *g, int p, int k);
static int closed_yaku(const mj_game *g, int p, const mj_win_in *in, const mj_score *s)
{
    uint8_t c[MJ_NKIND];
    int i, k, t, r, nank = 0;
    memcpy(c, in->closed, MJ_NKIND);
    for (i = 0; i < g->nmeld[p]; i++)
        if (g->meld[p][i].type == MJ_M_ANKAN) { c[MJ_KIND(g->meld[p][i].tiles[0])] += 3; nank++; }
    for (i = 0; i < s->nyaku; i++) {
        switch (s->yaku[i]) {
        case MJ_Y_HAKU: if (c[MJ_HAKU] >= 3) return 1; break;
        case MJ_Y_HATSU: if (c[MJ_HATSU] >= 3) return 1; break;
        case MJ_Y_CHUN: if (c[MJ_CHUN] >= 3) return 1; break;
        case MJ_Y_SEATWIND: if (c[MJ_E + in->seat_wind] >= 3) return 1; break;
        case MJ_Y_ROUNDWIND: if (c[MJ_E + in->round_wind] >= 3) return 1; break;
        case MJ_Y_SANSHOKU:
            for (r = 0; r < 7; r++) {
                int ok = 1;
                for (t = 0; t < 3; t++)
                    if (!c[t * 9 + r] || !c[t * 9 + r + 1] || !c[t * 9 + r + 2]) ok = 0;
                if (ok) return 1;
            }
            break;
        case MJ_Y_ITTSU:
            for (t = 0; t < 3; t++) {
                int ok = 1;
                for (k = 0; k < 9; k++) if (!c[t * 9 + k]) ok = 0;
                if (ok) return 1;
            }
            break;
        case MJ_Y_SANDOUKOU:
            for (r = 0; r < 9; r++) if (c[r] >= 3 && c[9 + r] >= 3 && c[18 + r] >= 3) return 1;
            break;
        case MJ_Y_SANANKOU: return 1;
        case MJ_Y_SHOUSANGEN: {
            int trip = 0, pair = 0;
            for (k = MJ_HAKU; k <= MJ_CHUN; k++) { if (c[k] >= 3) trip++; else if (c[k] == 2) pair++; }
            if (trip == 2 && pair == 1) return 1;
            break;
        }
        case MJ_Y_SANKANTSU: if (nank >= 3) return 1; break;
        default: break;
        }
    }
    return 0;
}

/* 完全先付け A: the first call is part of a yaku of the win (a), or a yaku is complete in the
 * uncalled part (b, closed_yaku). Returns 1 for a hand with no call. */
static int first_call_ok(const mj_game *g, int p, const mj_win_in *in, const mj_score *s)
{
    const mj_meld *m = 0;
    uint8_t tot[MJ_NKIND];
    int i, j, kind = 0xFF, trip, r, su;
    for (i = 0; i < g->nmeld[p]; i++) if (g->meld[p][i].type != MJ_M_ANKAN) { m = &g->meld[p][i]; break; }
    if (!m) return 1;
    if (closed_yaku(g, p, in, s)) return 1;                                                     /* (b) */
    for (j = 0; j < m->n; j++) if (MJ_KIND(m->tiles[j]) < kind) kind = MJ_KIND(m->tiles[j]);
    trip = m->type != MJ_M_CHI;
    memcpy(tot, in->closed, MJ_NKIND);
    for (i = 0; i < g->nmeld[p]; i++)
        for (j = 0; j < g->meld[p][i].n; j++) tot[MJ_KIND(g->meld[p][i].tiles[j])]++;
    r = kind % 9; su = kind / 9;
    for (i = 0; i < s->nyaku; i++) {
        switch (s->yaku[i]) {
        case MJ_Y_HAKU: if (trip && kind == MJ_HAKU) return 1; break;
        case MJ_Y_HATSU: if (trip && kind == MJ_HATSU) return 1; break;
        case MJ_Y_CHUN: if (trip && kind == MJ_CHUN) return 1; break;
        case MJ_Y_SEATWIND: if (trip && kind == MJ_E + in->seat_wind) return 1; break;
        case MJ_Y_ROUNDWIND: if (trip && kind == MJ_E + in->round_wind) return 1; break;
        case MJ_Y_TANYAO: case MJ_Y_HONITSU: case MJ_Y_CHINITSU: case MJ_Y_CHANTA: case MJ_Y_JUNCHAN:
        case MJ_Y_HONROUTOU: case MJ_Y_TOITOI:
            return 1;                                   /* these take in every group */
        case MJ_Y_SANSHOKU:
            if (!trip && kind < 27) {
                int ok = 1, t;
                for (t = 0; t < 3; t++)
                    if (t != su && !(tot[t * 9 + r] && tot[t * 9 + r + 1] && tot[t * 9 + r + 2])) ok = 0;
                if (ok) return 1;
            }
            break;
        case MJ_Y_ITTSU:
            if (!trip && kind < 27 && r % 3 == 0) {
                int ok = 1, t;
                for (t = 0; t < 9; t++) if (!tot[su * 9 + t]) ok = 0;
                if (ok) return 1;
            }
            break;
        case MJ_Y_SANDOUKOU:
            if (trip && kind < 27) {
                int ok = 1, t;
                for (t = 0; t < 3; t++) if (t != su && tot[t * 9 + r] < 3) ok = 0;
                if (ok) return 1;
            }
            break;
        case MJ_Y_SANKANTSU: if (m->n == 4) return 1; break;
        case MJ_Y_SHOUSANGEN: if (trip && kind >= MJ_HAKU) return 1; break;
        case MJ_Y_HAITEI: case MJ_Y_HOUTEI: case MJ_Y_RINSHAN: case MJ_Y_CHANKAN:
            return 1;                                   /* the owner, 2026-12-14: these count as yaku */
        default: break;
        }
    }
    return 0;
}

/* scores seat p winning; returns 1 if it is a legal win */
static int try_win(const mj_game *g, int p, int extra, uint16_t flags, mj_score *s)
{
    mj_win_in in;
    int mode = g->rules.atozuke;
    win_input(g, p, extra, flags, &in);
    if (!mj_agari(in.closed)) return 0;
    if (!mj_score_hand(&g->rules, &in, s)) return 0;
    if (mode == MJ_ATO_ARI || s->yakuman) return 1;
    if (mode == MJ_ATO_SAKI) {
        if (!first_call_ok(g, p, &in, s)) return 0;
        if (g->riichi[p] || (is_menzen(g, p) && (flags & MJ_W_TSUMO))) return 1;
        return all_waits_yaku(g, p, &in, 1);
    }
    return g->riichi[p] || all_waits_yaku(g, p, &in, 0);
}

/* 完全先付け: an open hand is tenpai at an exhaustive draw only if some wait would be a legal tsumo */
static int tenpai_saki(const mj_game *g, int p)
{
    mj_score s;
    int k;
    if (!has_waits(g->waits[p])) return 0;
    if (g->rules.atozuke != MJ_ATO_SAKI || is_menzen(g, p)) return 1;
    for (k = 0; k < 34; k++)
        if (MJ_WAIT_HAS(g->waits[p], k) && try_win(g, p, k * 4 + 3, MJ_W_TSUMO, &s)) return 1;
    return 0;
}

static uint16_t tsumo_flags(const mj_game *g, int p)
{
    uint16_t f = MJ_W_TSUMO;
    if (g->rinshan_now) f |= MJ_W_RINSHAN;
    else if (LIVE(g) == 0) f |= MJ_W_HAITEI;
    if (g->fresh[p] && !g->any_call) f |= (p == g->dealer) ? MJ_W_TENHOU : MJ_W_CHIIHOU;
    return f;
}

static int can_ron(const mj_game *g, int p, int tile, int chankan, mj_score *s)
{
    uint16_t f = 0;
    if (!MJ_WAIT_HAS(g->waits[p], MJ_KIND(tile)) || furiten(g, p)) return 0;
    if (chankan) f |= MJ_W_CHANKAN;
    else if (LIVE(g) == 0) f |= MJ_W_HOUTEI;
    return try_win(g, p, tile, f, s);
}

/* ---- 後付けなし: is a yakuhai triplet settled after this call? ---- */
static int is_yakuhai(const mj_game *g, int p, int k)
{
    return k >= MJ_HAKU || k == MJ_E + seat_wind(g, p) || k == MJ_E + g->round_wind;
}

static int yaku_settled(const mj_game *g, int p, const uint8_t c[MJ_NKIND], int called_kind_trip)
{
    int i, k;
    if (called_kind_trip != MJ_NONE && is_yakuhai(g, p, called_kind_trip)) return 1;
    for (i = 0; i < g->nmeld[p]; i++) {
        const mj_meld *m = &g->meld[p][i];
        if (m->type != MJ_M_CHI && is_yakuhai(g, p, MJ_KIND(m->tiles[0]))) return 1;
    }
    for (k = MJ_E; k < 34; k++) if (c[k] >= 3 && is_yakuhai(g, p, k)) return 1;
    return 0;
}

/* MJ_ATO_NASHI: after the call (closed counts c, the new meld), some allowed discard leaves a
 * tenpai hand where every wait has a yaku (ron, no situation yaku, dora do not count) */
static int call_tenpai_yaku(const mj_game *g, int p, uint8_t *c, int mtype, int mkind, int b0, int b1)
{
    mj_win_in in;
    mj_score s;
    int i, j, d, k;
    memset(&in, 0, sizeof in);
    for (i = 0; i < g->nmeld[p]; i++) {
        const mj_meld *m = &g->meld[p][i];
        uint8_t lo = 0xFF;
        for (j = 0; j < m->n; j++) if (MJ_KIND(m->tiles[j]) < lo) lo = MJ_KIND(m->tiles[j]);
        in.meld[i].type = m->type == MJ_M_KAKAN ? MJ_M_MINKAN : m->type;
        in.meld[i].kind = lo;
    }
    in.meld[i].type = (uint8_t)mtype;
    in.meld[i].kind = (uint8_t)mkind;
    in.nmeld = (uint8_t)(i + 1);
    in.seat_wind = (uint8_t)seat_wind(g, p);
    in.round_wind = g->round_wind;
    if (mtype == MJ_M_MINKAN) {   /* the player draws from the dead wall first: no discard to try */
        b0 = b1 = -2;
    }
    for (d = 0; d < 34; d++) {
        int nw = 0, bad = 0;
        if (mtype != MJ_M_MINKAN) {
            if (!c[d] || d == b0 || d == b1) continue;
            c[d]--;
        } else if (d) break;
        for (k = 0; k < 34 && !bad; k++) {
            if (c[k] >= 4) continue;
            c[k]++;
            if (mj_agari(c)) {
                memcpy(in.closed, c, MJ_NKIND);
                in.win = (uint8_t)k;
                nw++;
                if (!mj_score_hand(&g->rules, &in, &s)) bad = 1;
            }
            c[k]--;
        }
        if (mtype != MJ_M_MINKAN) c[d]++;
        if (nw && !bad) return 1;
    }
    return 0;
}

static int call_allowed(const mj_game *g, int p, uint8_t *c, int mtype, int mkind, int trip_kind, int b0, int b1)
{
    int a = g->rules.atozuke;
    if (a < MJ_ATO_YAKUHAI || yaku_settled(g, p, c, trip_kind)) return 1;
    return a == MJ_ATO_NASHI && call_tenpai_yaku(g, p, c, mtype, mkind, b0, b1);
}

/* after a call with hand counts c (used tiles removed), is there a discard outside ban? */
static int has_discard(const uint8_t c[MJ_NKIND], int b0, int b1)
{
    int k;
    for (k = 0; k < 34; k++) if (c[k] && k != b0 && k != b1) return 1;
    return 0;
}

static int find_ids(const mj_game *g, int p, int kind, uint8_t *ids, int max)
{
    int i, n = 0;
    for (i = 0; i < g->nhand[p] && n < max; i++) if (MJ_KIND(g->hand[p][i]) == kind) ids[n++] = g->hand[p][i];
    return n;
}

/* for one kind: up to two representative ids (one red, one not) */
static int variants(const mj_game *g, int p, int kind, uint8_t *v)
{
    uint8_t ids[4];
    int i, n = find_ids(g, p, kind, ids, 4), m = 0, hr = 0, hn = 0;
    for (i = 0; i < n; i++) {
        if (is_red(g, ids[i])) { if (!hr) { v[m++] = ids[i]; hr = 1; } }
        else if (!hn) { v[m++] = ids[i]; hn = 1; }
    }
    return m;
}

#define PUSH(T, TL, A, B) do { if (n < max) { out[n].type = (T); out[n].tile = (uint8_t)(TL); \
    out[n].t1 = (uint8_t)(A); out[n].t2 = (uint8_t)(B); } n++; } while (0)

static int call_options(const mj_game *g, int p, mj_action *out, int max)
{
    int n = 0, t = g->last_tile, k = MJ_KIND(t), d = g->last_from, i, j;
    uint8_t c[MJ_NKIND];
    mj_score s;
    if (p == d) return 0;
    if (can_ron(g, p, t, g->call_kakan, &s)) PUSH(MJ_A_RON, t, 0, 0);
    if (!g->call_kakan && !g->riichi[p] && LIVE(g) > 0) {
        closed_counts(g, p, c);
        /* pon (with each red/non-red choice of the two tiles) */
        if (c[k] >= 2) {
            uint8_t ids[4];
            int m = find_ids(g, p, k, ids, 4), a, b;
            uint8_t seen[3] = {0, 0, 0};
            c[k] -= 2;
            if (has_discard(c, k, MJ_NONE) && call_allowed(g, p, c, MJ_M_PON, k, k, k, MJ_NONE))
                for (a = 0; a < m; a++) for (b = a + 1; b < m; b++) {
                    int r = is_red(g, ids[a]) + is_red(g, ids[b]);
                    if (seen[r]) continue;
                    seen[r] = 1;
                    PUSH(MJ_A_PON, t, ids[a], ids[b]);
                }
            c[k] += 2;
        }
        if (c[k] >= 3 && g->kans < 4) {
            c[k] -= 3;
            if (call_allowed(g, p, c, MJ_M_MINKAN, k, k, MJ_NONE, MJ_NONE)) PUSH(MJ_A_MINKAN, t, 0, 0);
            c[k] += 3;
        }
        /* chi: next seat only */
        if (p == ((d + 1) & 3) && k < 27) {
            int r = k % 9, lo;
            for (lo = k - 2; lo <= k; lo++) {
                int a = -1, b = -1, b0, b1;
                uint8_t va[2], vb[2];
                int na, nb;
                if (lo < k - r || lo + 2 > k - r + 8) continue;
                for (j = lo; j <= lo + 2; j++) if (j != k) { if (a < 0) a = j; else b = j; }
                if (!c[a] || !c[b]) continue;
                b0 = k; b1 = MJ_NONE;
                if (lo == k && (k % 9) <= 5) b1 = k + 3;
                if (lo == k - 2 && (k % 9) >= 3) b1 = k - 3;
                c[a]--; c[b]--;
                if (has_discard(c, b0, b1) && call_allowed(g, p, c, MJ_M_CHI, lo, MJ_NONE, b0, b1)) {
                    na = variants(g, p, a, va);
                    nb = variants(g, p, b, vb);
                    for (i = 0; i < na; i++) for (j = 0; j < nb; j++) PUSH(MJ_A_CHI, t, va[i], vb[j]);
                }
                c[a]++; c[b]++;
            }
        }
    }
    if (n) PUSH(MJ_A_PASS, 0, 0, 0);
    return n;
}

static int ten_after_discard(const mj_game *g, int p, int id)
{
    uint8_t c[MJ_NKIND], own[MJ_NKIND], w[5];
    closed_counts(g, p, c);
    c[MJ_KIND(id)]--;
    own_counts(g, p, c, own);
    return mj_waits(c, own, w) > 0;
}

static int riichi_ankan_ok(const mj_game *g, int p, int k)
{
    uint8_t c[MJ_NKIND], own[MJ_NKIND], w[5];
    if (MJ_KIND(g->drawn) != k) return 0;
    closed_counts(g, p, c);
    c[k] = 0;
    own_counts(g, p, c, own);
    own[k] = 4;
    mj_waits(c, own, w);
    for (k = 0; k < 5; k++) if (w[k] != g->waits[p][k]) return 0;
    return 1;
}

static int turn_options(const mj_game *g, int p, mj_action *out, int max)
{
    int n = 0, i, k;
    uint8_t c[MJ_NKIND];
    mj_score s;
    closed_counts(g, p, c);
    if (g->drawn != MJ_NONE) {
        if (try_win(g, p, MJ_NONE, tsumo_flags(g, p), &s)) PUSH(MJ_A_TSUMO, g->drawn, 0, 0);
        if (g->fresh[p] && !g->any_call) {
            int y = 0;
            for (k = 0; k < 34; k++) if (c[k] && mj_is_yaochu(k)) y++;
            if (y >= 9) PUSH(MJ_A_KYUSHU, 0, 0, 0);
        }
        if (LIVE(g) > 0 && g->kans < 4) {
            for (k = 0; k < 34; k++)
                if (c[k] == 4 && (!g->riichi[p] || riichi_ankan_ok(g, p, k))) PUSH(MJ_A_ANKAN, 0, k, 0);
            if (!g->riichi[p])
                for (i = 0; i < g->nmeld[p]; i++)
                    if (g->meld[p][i].type == MJ_M_PON) {
                        uint8_t id;
                        if (find_ids(g, p, MJ_KIND(g->meld[p][i].tiles[0]), &id, 1)) PUSH(MJ_A_KAKAN, id, i, 0);
                    }
        }
    }
    if (g->riichi[p]) {
        PUSH(MJ_A_DISCARD, g->drawn, 0, 0);
        return n;
    }
    {
        int can_riichi = g->drawn != MJ_NONE && is_menzen(g, p) && g->score[p] >= 1000 && LIVE(g) >= 4;
        for (i = 0; i < g->nhand[p]; i++) {
            int id = g->hand[p][i], kk = MJ_KIND(id), dup = 0, j;
            if (kk == g->ban[0] || kk == g->ban[1]) continue;
            for (j = 0; j < i; j++)  /* same kind and same redness: one choice */
                if (MJ_KIND(g->hand[p][j]) == kk && is_red(g, g->hand[p][j]) == is_red(g, id)) dup = 1;
            if (dup) continue;
            PUSH(MJ_A_DISCARD, id, 0, 0);
            if (can_riichi && ten_after_discard(g, p, id)) PUSH(MJ_A_RIICHI, id, 0, 0);
        }
    }
    return n;
}

int mj_legal(const mj_game *g, int seat, mj_action *out, int max)
{
    if (seat < 0 || seat > 3 || !(g->need & (1 << seat))) return 0;
    if (g->phase == MJ_PH_TURN) return turn_options(g, seat, out, max);
    if (g->phase == MJ_PH_CALL) return call_options(g, seat, out, max);
    return 0;
}

/* ---- hand flow ---- */
static void deal(mj_game *g);

static void end_hand(mj_game *g)
{
    int i;
    g->phase = MJ_PH_HAND_OVER;
    g->need = 0;
    for (i = 0; i < 4; i++) g->score[i] += g->result.delta[i];
}

static void exhaustive(mj_game *g)
{
    mj_result *r = &g->result;
    int i, nt = 0;
    memset(r, 0, sizeof *r);
    r->type = MJ_END_EXHAUST;
    for (i = 0; i < 4; i++) if (tenpai_saki(g, i)) { r->tenpai |= (uint8_t)(1 << i); nt++; }
    if (nt > 0 && nt < 4)
        for (i = 0; i < 4; i++) r->delta[i] = (r->tenpai >> i & 1) ? 3000 / nt : -3000 / (4 - nt);
    r->dealer_keeps = g->rules.renchan_tenpai ? (r->tenpai >> g->dealer & 1) : 0;
    end_hand(g);
}

static void abortive(mj_game *g, int type)
{
    memset(&g->result, 0, sizeof g->result);
    g->result.type = (uint8_t)type;
    g->result.dealer_keeps = 1;
    end_hand(g);
}

static void begin_turn(mj_game *g, int p, int tile, int rinshan)
{
    g->hand[p][g->nhand[p]++] = (uint8_t)tile;
    g->drawn = (uint8_t)tile;
    g->rinshan_now = (uint8_t)rinshan;
    g->fur_temp[p] = 0;
    g->turn = (uint8_t)p;
    g->phase = MJ_PH_TURN;
    g->need = (uint8_t)(1 << p);
    g->ban[0] = g->ban[1] = MJ_NONE;
}

static void draw_live(mj_game *g, int p)
{
    if (LIVE(g) <= 0) { exhaustive(g); return; }
    begin_turn(g, p, g->wall[g->next++], 0);
}

static void draw_rinshan(mj_game *g, int p)
{
    int t = g->wall[MJ_NTILE - 1 - g->nrinshan];
    g->nrinshan++;
    g->live_end--;
    begin_turn(g, p, t, 1);
}

static void break_first(mj_game *g)
{
    int i;
    g->any_call = 1;
    for (i = 0; i < 4; i++) g->ippatsu[i] = 0;
}

static void settle_win(mj_game *g, int nwin, const uint8_t *w, const mj_score *sc, int from, int tile, int tsumo)
{
    mj_result *r = &g->result;
    int i, j;
    memset(r, 0, sizeof *r);
    r->type = tsumo ? MJ_END_TSUMO : MJ_END_RON;
    r->nwin = (uint8_t)nwin;
    r->from = (uint8_t)from;
    r->win_tile = (uint8_t)tile;
    for (i = 0; i < nwin; i++) {
        int p = w[i], dealer = p == g->dealer, h = i == 0 ? g->honba : 0;
        mj_pay pay;
        r->winner[i] = (uint8_t)p;
        r->score[i] = sc[i];
        if (dealer) r->dealer_keeps = 1;
        mj_payment(sc[i].base, dealer, h, &pay);
        if (tsumo) {
            for (j = 0; j < 4; j++) {
                int32_t a;
                if (j == p) continue;
                a = (!dealer && j == g->dealer) ? pay.tsumo_dealer : pay.tsumo_other;
                r->delta[j] -= a; r->delta[p] += a;
            }
        } else {
            r->delta[from] -= pay.ron; r->delta[p] += pay.ron;
        }
        if (i == 0) { r->delta[p] += 1000 * g->sticks; g->sticks = 0; }
    }
    end_hand(g);
}

static void confirm_riichi(mj_game *g)
{
    int p = g->riichi_pending;
    if (p == MJ_NONE) return;
    g->riichi_pending = MJ_NONE;
    g->score[p] -= 1000;
    g->sticks++;
    g->ippatsu[p] = 1;
}

static void after_pass(mj_game *g)
{
    int i, k = MJ_KIND(g->last_tile);
    /* everyone who could have won on this tile and did not: furiten */
    for (i = 0; i < 4; i++) {
        if (i == g->last_from || !MJ_WAIT_HAS(g->waits[i], k)) continue;
        g->fur_temp[i] = 1;
        if (g->riichi[i]) g->fur_riichi[i] = 1;
    }
}

static void finish_kakan(mj_game *g)
{
    int p = g->last_from;
    g->kans++;
    g->pending_dora++;
    break_first(g);
    draw_rinshan(g, p);
}

static void open_call(mj_game *g)
{
    g->phase = MJ_PH_CALL;
    g->need = 0;
    g->got = 0;
}

static void after_discard(mj_game *g)
{
    int i, n;
    mj_action tmp[16];
    open_call(g);
    for (i = 0; i < 4; i++) {
        g->need |= 1 << i; /* call_options checks need via mj_legal; compute directly */
        n = call_options(g, i, tmp, 16);
        if (!n) g->need &= (uint8_t)~(1 << i);
    }
    if (g->need) return;
    confirm_riichi(g);
    after_pass(g);
    if (LIVE(g) <= 0) exhaustive(g);
    else draw_live(g, (g->last_from + 1) & 3);
}

static void do_discard(mj_game *g, int p, int id, int riichi)
{
    uint8_t f = 0;
    remove_tile(g, p, id);
    if (id == g->drawn) f |= MJ_RF_TSUMOGIRI;
    if (g->riichi[p]) g->ippatsu[p] = 0;  /* ippatsu ends with the next own discard */
    if (riichi) {
        f |= MJ_RF_RIICHI;
        g->riichi[p] = (g->fresh[p] && !g->any_call) ? 2 : 1;
        g->riichi_pending = (uint8_t)p;
    }
    if (g->nriver[p] < MJ_RIVER) {
        g->river[p][g->nriver[p]] = (uint8_t)id;
        g->rflag[p][g->nriver[p]] = f;
        g->nriver[p]++;
    }
    g->fresh[p] = 0;
    g->ndora = (uint8_t)(g->ndora + g->pending_dora);
    g->pending_dora = 0;
    g->drawn = MJ_NONE;
    g->ban[0] = g->ban[1] = MJ_NONE;
    update_waits(g, p);
    g->last_tile = (uint8_t)id;
    g->last_from = (uint8_t)p;
    g->call_kakan = 0;
    after_discard(g);
}

static void resolve_calls(mj_game *g)
{
    int d = g->last_from, t = g->last_tile, i, p;
    uint8_t w[3];
    mj_score sc[3];
    int nw = 0;
    for (i = 1; i < 4; i++) {
        p = (d + i) & 3;
        if ((g->need >> p & 1) && g->resp[p].type == MJ_A_RON) {
            can_ron(g, p, t, g->call_kakan, &sc[nw]);
            w[nw++] = (uint8_t)p;
        }
    }
    if (nw) {
        if (g->rules.head_bump) nw = 1;
        else if (nw == 3 && g->rules.triple_ron_draw) { abortive(g, MJ_END_TRIPLE_RON); return; }
        g->riichi_pending = MJ_NONE;
        if (g->call_kakan) {
            /* chankan: the added tile goes back off the kan */
            for (i = 0; i < g->nmeld[d]; i++)
                if (g->meld[d][i].type == MJ_M_KAKAN && g->meld[d][i].tiles[3] == t) {
                    g->meld[d][i].type = MJ_M_PON; g->meld[d][i].n = 3;
                }
        } else g->rflag[d][g->nriver[d] - 1] |= MJ_RF_CALLED;
        g->hand[w[0]][g->nhand[w[0]]++] = (uint8_t)t;
        settle_win(g, nw, w, sc, d, t, 0);
        return;
    }
    confirm_riichi(g);
    after_pass(g);
    if (g->call_kakan) { finish_kakan(g); return; }
    for (p = 0; p < 4; p++) {
        const mj_action *a = &g->resp[p];
        mj_meld *m;
        if (!(g->need >> p & 1) || (a->type != MJ_A_PON && a->type != MJ_A_MINKAN)) continue;
        m = &g->meld[p][g->nmeld[p]++];
        m->from = (uint8_t)d;
        m->tiles[0] = (uint8_t)t;
        if (a->type == MJ_A_PON) {
            m->type = MJ_M_PON; m->n = 3; m->tiles[1] = a->t1; m->tiles[2] = a->t2;
            remove_tile(g, p, a->t1); remove_tile(g, p, a->t2);
        } else {
            uint8_t ids[3];
            find_ids(g, p, MJ_KIND(t), ids, 3);
            m->type = MJ_M_MINKAN; m->n = 4;
            for (i = 0; i < 3; i++) { m->tiles[1 + i] = ids[i]; remove_tile(g, p, ids[i]); }
        }
        g->rflag[d][g->nriver[d] - 1] |= MJ_RF_CALLED;
        g->fur_temp[p] = 0;   /* the call is the player's turn: same-turn furiten ends */
        break_first(g);
        if (a->type == MJ_A_MINKAN) {
            g->kans++;
            g->pending_dora++;
            draw_rinshan(g, p);
        } else {
            g->turn = (uint8_t)p; g->phase = MJ_PH_TURN; g->need = (uint8_t)(1 << p);
            g->drawn = MJ_NONE; g->rinshan_now = 0;
            g->ban[0] = MJ_KIND(t); g->ban[1] = MJ_NONE;
        }
        return;
    }
    p = (d + 1) & 3;
    if ((g->need >> p & 1) && g->resp[p].type == MJ_A_CHI) {
        const mj_action *a = &g->resp[p];
        mj_meld *m = &g->meld[p][g->nmeld[p]++];
        int k = MJ_KIND(t), lo = k;
        if (MJ_KIND(a->t1) < lo) lo = MJ_KIND(a->t1);
        if (MJ_KIND(a->t2) < lo) lo = MJ_KIND(a->t2);
        m->type = MJ_M_CHI; m->n = 3; m->from = (uint8_t)d;
        m->tiles[0] = (uint8_t)t; m->tiles[1] = a->t1; m->tiles[2] = a->t2;
        remove_tile(g, p, a->t1); remove_tile(g, p, a->t2);
        g->rflag[d][g->nriver[d] - 1] |= MJ_RF_CALLED;
        g->fur_temp[p] = 0;
        break_first(g);
        g->turn = (uint8_t)p; g->phase = MJ_PH_TURN; g->need = (uint8_t)(1 << p);
        g->drawn = MJ_NONE; g->rinshan_now = 0;
        g->ban[0] = (uint8_t)k; g->ban[1] = MJ_NONE;
        if (lo == k && k % 9 <= 5) g->ban[1] = (uint8_t)(k + 3);
        if (lo == k - 2 && k % 9 >= 3) g->ban[1] = (uint8_t)(k - 3);
        return;
    }
    if (LIVE(g) <= 0) exhaustive(g);
    else draw_live(g, (d + 1) & 3);
}

static int same_action(const mj_action *a, const mj_action *b)
{
    return a->type == b->type && a->tile == b->tile && a->t1 == b->t1 && a->t2 == b->t2;
}

int mj_submit(mj_game *g, int p, const mj_action *a)
{
    mj_action list[64];
    int n = mj_legal(g, p, list, 64), i, ok = 0;
    if (n > 64) n = 64;
    for (i = 0; i < n; i++) if (same_action(&list[i], a)) ok = 1;
    if (!ok) return -1;
    if (g->phase == MJ_PH_CALL) {
        g->resp[p] = *a;
        g->got |= (uint8_t)(1 << p);
        if (g->got == g->need) resolve_calls(g);
        return 0;
    }
    switch (a->type) {
    case MJ_A_DISCARD: do_discard(g, p, a->tile, 0); break;
    case MJ_A_RIICHI: do_discard(g, p, a->tile, 1); break;
    case MJ_A_TSUMO: {
        mj_score s;
        uint8_t w = (uint8_t)p;
        try_win(g, p, MJ_NONE, tsumo_flags(g, p), &s);
        settle_win(g, 1, &w, &s, p, g->drawn, 1);
        break;
    }
    case MJ_A_KYUSHU: abortive(g, MJ_END_KYUSHU); break;
    case MJ_A_ANKAN: {
        mj_meld *m = &g->meld[p][g->nmeld[p]++];
        uint8_t ids[4];
        find_ids(g, p, a->t1, ids, 4);
        m->type = MJ_M_ANKAN; m->n = 4; m->from = (uint8_t)p;
        for (i = 0; i < 4; i++) { m->tiles[i] = ids[i]; remove_tile(g, p, ids[i]); }
        g->kans++;
        g->ndora = (uint8_t)(g->ndora + g->pending_dora + 1);
        g->pending_dora = 0;
        break_first(g);
        draw_rinshan(g, p);
        break;
    }
    case MJ_A_KAKAN: {
        mj_meld *m = &g->meld[p][a->t1];
        remove_tile(g, p, a->tile);
        m->type = MJ_M_KAKAN; m->n = 4; m->tiles[3] = a->tile;
        g->drawn = MJ_NONE;
        g->last_tile = a->tile;
        g->last_from = (uint8_t)p;
        g->call_kakan = 1;
        {
            mj_action tmp[4];
            open_call(g);
            for (i = 0; i < 4; i++) {
                g->need |= 1 << i;
                if (!call_options(g, i, tmp, 4)) g->need &= (uint8_t)~(1 << i);
            }
            if (!g->need) { after_pass(g); finish_kakan(g); }
        }
        break;
    }
    default: return -1;
    }
    return 0;
}

static void deal(mj_game *g)
{
    int i, j, p;
    mj_wall_make(g->seeds, g->hand_count, g->wall);
    g->hand_count++;
    g->next = 0;
    g->live_end = MJ_NTILE - DEAD;
    g->nrinshan = 0;
    g->ndora = 1;
    g->pending_dora = 0;
    g->kans = 0;
    g->any_call = 0;
    g->riichi_pending = MJ_NONE;
    g->drawn = MJ_NONE;
    memset(g->nmeld, 0, sizeof g->nmeld);
    memset(g->nriver, 0, sizeof g->nriver);
    for (i = 0; i < 4; i++) {
        g->nhand[i] = 0;
        g->riichi[i] = g->ippatsu[i] = g->fur_temp[i] = g->fur_riichi[i] = 0;
        g->fresh[i] = 1;
    }
    for (j = 0; j < 13; j++)
        for (i = 0; i < 4; i++) {
            p = (g->dealer + i) & 3;
            g->hand[p][g->nhand[p]++] = g->wall[g->next++];
        }
    for (i = 0; i < 4; i++) update_waits(g, i);
    memset(&g->result, 0, sizeof g->result);
    draw_live(g, g->dealer);
}

void mj_game_init(mj_game *g, const mj_rules *r, const uint32_t seeds[4])
{
    int i;
    memset(g, 0, sizeof *g);
    g->rules = *r;
    memcpy(g->seeds, seeds, sizeof g->seeds);
    for (i = 0; i < 4; i++) g->score[i] = r->start_points;
    deal(g);
}

void mj_game_resume(mj_game *g, const mj_rules *r, const uint32_t seeds[4], uint16_t hand_no,
                    uint8_t round_wind, uint8_t kyoku, uint8_t dealer, uint8_t honba, uint8_t sticks,
                    const int32_t score[4])
{
    memset(g, 0, sizeof *g);
    g->rules = *r;
    memcpy(g->seeds, seeds, sizeof g->seeds);
    memcpy(g->score, score, sizeof g->score);
    g->hand_count = hand_no;
    g->round_wind = round_wind; g->kyoku = kyoku; g->dealer = (uint8_t)(dealer & 3);
    g->honba = honba; g->sticks = sticks;
    deal(g);
}

static void ranking(const mj_game *g, uint8_t rank[4])
{
    int i, j;
    for (i = 0; i < 4; i++) rank[i] = (uint8_t)i;
    /* stable by seat: seat 0 is the starting dealer */
    for (i = 1; i < 4; i++)
        for (j = i; j > 0 && g->score[rank[j]] > g->score[rank[j - 1]]; j--) {
            uint8_t t = rank[j]; rank[j] = rank[j - 1]; rank[j - 1] = t;
        }
}

void mj_final(const mj_game *g, uint8_t rank[4], int32_t result[4])
{
    int i;
    ranking(g, rank);
    for (i = 0; i < 4; i++) {
        int p = rank[i];
        result[p] = g->score[p] - g->rules.return_points + g->rules.uma[i];
        if (i == 0) result[p] += 4 * (g->rules.return_points - g->rules.start_points);
    }
}

void mj_next_hand(mj_game *g)
{
    const mj_result *r = &g->result;
    int keep = r->dealer_keeps, over = 0, i, last_round = g->rules.east_only ? 0 : 1;
    int all_last = g->round_wind == last_round && g->kyoku == 3;
    if (g->phase != MJ_PH_HAND_OVER) return;
    if (g->rules.bust_end)
        for (i = 0; i < 4; i++) if (g->score[i] < 0) over = 1;
    if (all_last && !keep) over = 1;
    if (all_last && keep && g->rules.agari_yame) {
        uint8_t rank[4];
        ranking(g, rank);
        if (rank[0] == g->dealer && g->score[rank[1]] < g->score[g->dealer]) over = 1;
    }
    if (over) {
        if (g->rules.sticks_to_top && g->sticks) {
            uint8_t rank[4];
            ranking(g, rank);
            g->score[rank[0]] += 1000 * g->sticks;
            g->sticks = 0;
        }
        g->phase = MJ_PH_GAME_OVER;
        g->need = 0;
        return;
    }
    if (keep) g->honba++;
    else {
        g->honba = (r->type == MJ_END_RON || r->type == MJ_END_TSUMO) ? 0 : (uint8_t)(g->honba + 1);
        g->dealer = (g->dealer + 1) & 3;
        if (++g->kyoku == 4) { g->kyoku = 0; g->round_wind++; }
    }
    deal(g);
}

void mj_get_view(const mj_game *g, int seat, mj_view *v)
{
    int i;
    memset(v, 0, sizeof *v);
    v->seat = (uint8_t)seat;
    memcpy(v->hand, g->hand[seat], sizeof v->hand);
    v->nhand = g->nhand[seat];
    v->drawn = g->turn == seat ? g->drawn : MJ_NONE;
    memcpy(v->meld, g->meld, sizeof v->meld);
    memcpy(v->nmeld, g->nmeld, sizeof v->nmeld);
    memcpy(v->river, g->river, sizeof v->river);
    memcpy(v->rflag, g->rflag, sizeof v->rflag);
    memcpy(v->nriver, g->nriver, sizeof v->nriver);
    memcpy(v->score, g->score, sizeof v->score);
    memcpy(v->riichi, g->riichi, sizeof v->riichi);
    v->ndora = g->ndora;
    for (i = 0; i < g->ndora; i++) v->dora_ind[i] = g->wall[131 - 2 * i];
    v->round_wind = g->round_wind; v->kyoku = g->kyoku; v->dealer = g->dealer;
    v->honba = g->honba; v->sticks = g->sticks; v->live_left = (uint8_t)LIVE(g);
    v->phase = g->phase; v->turn = g->turn; v->last_tile = g->last_tile; v->last_from = g->last_from;
}

/* ---- random player ---- */
static int rnd_choose(mj_player *self, const mj_view *v, const mj_action *acts, int n)
{
    uint32_t x = self->state;
    (void)v; (void)acts;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    self->state = x;
    return (int)(((uint64_t)x * (uint32_t)n) >> 32);
}

void mj_random_player(mj_player *p, uint32_t seed)
{
    p->choose = rnd_choose;
    p->state = seed ? seed : 0x9E3779B9u;
}
