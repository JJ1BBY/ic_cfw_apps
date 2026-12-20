/* SPDX-License-Identifier: MIT */
/* Yaku, fu and points. */
#include <string.h>
#include "mj.h"

enum { G_SEQ, G_TRIP, G_KAN };
typedef struct { uint8_t t, k, open, conc; } grp;

typedef struct {
    const mj_rules *r;
    const mj_win_in *in;
    uint8_t c[MJ_NKIND];   /* closed tiles still to split */
    uint8_t tot[MJ_NKIND]; /* every tile of the hand */
    uint8_t set_t[4], set_k[4];
    uint8_t ns, need, pair;
    mj_score best;
    mj_score cur;
} ctx;

static void add_yaku(mj_score *s, int y, int h)
{
    if (s->nyaku < MJ_MAXYAKU) { s->yaku[s->nyaku] = (uint8_t)y; s->yhan[s->nyaku] = (uint8_t)h; s->nyaku++; }
}

static int is_dragon(int k) { return k >= MJ_HAKU; }
static int suit_of(int k) { return k < 27 ? k / 9 : 3; }

/* yakuhai of a pair/triplet kind for this hand: number of yakuhai it stands for */
static int yakuhai_count(const mj_win_in *in, int k)
{
    int n = 0;
    if (is_dragon(k)) n++;
    if (k == MJ_E + in->seat_wind) n++;
    if (k == MJ_E + in->round_wind) n++;
    return n;
}

static int is_green(int k)
{
    return k == 19 || k == 20 || k == 21 || k == 23 || k == 25 || k == MJ_HATSU;
}

/* properties of the whole tile set (any shape) */
typedef struct { uint8_t honors, terms, simples, suits; uint8_t green; } tileprops;
static void props(const uint8_t *tot, tileprops *p)
{
    int k;
    memset(p, 0, sizeof *p);
    p->green = 1;
    for (k = 0; k < 34; k++) {
        if (!tot[k]) continue;
        if (k >= 27) p->honors = 1;
        else {
            p->suits |= (uint8_t)(1 << suit_of(k));
            if (mj_is_yaochu(k)) p->terms = 1; else p->simples = 1;
        }
        if (!is_green(k)) p->green = 0;
    }
}
static int one_suit(int m) { return m == 1 || m == 2 || m == 4; }

static int32_t base_points(const mj_rules *r, mj_score *s)
{
    int32_t b;
    if (s->yakuman) { s->limit = 5; return 8000 * s->yakuman; }
    if (s->han >= 13 && r->kazoe) { s->limit = 5; return 8000; }
    if (s->han >= 11) { s->limit = 4; return 6000; }
    if (s->han >= 8) { s->limit = 3; return 4000; }
    if (s->han >= 6) { s->limit = 2; return 3000; }
    if (s->han >= 5) { s->limit = 1; return 2000; }
    b = (int32_t)s->fu << (2 + s->han);
    if (b > 2000 || (r->kiriage && b >= 1920)) { s->limit = 1; b = 2000; }
    else s->limit = 0;
    return b;
}

static void count_dora(const ctx *x, mj_score *s)
{
    const mj_win_in *in = x->in;
    int i, d = 0, u = 0;
    for (i = 0; i < in->ndora && i < 5; i++) d += x->tot[mj_dora_of(in->dora_ind[i])];
    if (in->flags & MJ_W_RIICHI)
        for (i = 0; i < in->nura && i < 5; i++) u += x->tot[mj_dora_of(in->ura_ind[i])];
    if (d) add_yaku(s, MJ_Y_DORA, d);
    if (u) add_yaku(s, MJ_Y_URA, u);
    if (in->aka) add_yaku(s, MJ_Y_AKA, in->aka);
    s->han = (uint8_t)(s->han + d + u + in->aka);
}

/* yakuman from the tile set alone + tenhou/chiihou; returns multiple */
static int common_yakuman(const ctx *x, mj_score *s, const tileprops *p)
{
    const mj_win_in *in = x->in;
    int n = 0;
    if (in->flags & MJ_W_TENHOU) { add_yaku(s, MJ_Y_TENHOU, 1); n++; }
    if (in->flags & MJ_W_CHIIHOU) { add_yaku(s, MJ_Y_CHIIHOU, 1); n++; }
    if (!p->suits) { add_yaku(s, MJ_Y_TSUUIISOU, 1); n++; }
    if (p->green) { add_yaku(s, MJ_Y_RYUUIISOU, 1); n++; }
    return n;
}

/* combine the yakuman of a shape: n multiples found */
static void finish_yakuman(const mj_rules *r, mj_score *s, int n)
{
    int i;
    if (!r->double_yakuman)
        for (i = 0; i < s->nyaku; i++) if (s->yhan[i] > 1) s->yhan[i] = 1;
    n = 0;
    for (i = 0; i < s->nyaku; i++) n += s->yhan[i];
    if (!r->yakuman_stack && n > 1) {
        /* keep the single best (a double one if allowed) */
        int bi = 0;
        for (i = 1; i < s->nyaku; i++) if (s->yhan[i] > s->yhan[bi]) bi = i;
        s->yaku[0] = s->yaku[bi]; s->yhan[0] = s->yhan[bi]; s->nyaku = 1;
        n = s->yhan[0];
    }
    s->yakuman = (uint8_t)n;
    s->han = 0;
    s->fu = 0;
    s->ok = 1;
    s->base = base_points(r, s);
}

static int better(const mj_score *a, const mj_score *b)
{
    if (!b->ok) return a->ok;
    if (!a->ok) return 0;
    if (a->base != b->base) return a->base > b->base;
    if (a->han != b->han) return a->han > b->han;
    return a->fu > b->fu;
}

static void situational(const mj_win_in *in, mj_score *s, int menzen)
{
    uint16_t f = in->flags;
    if (f & MJ_W_DRIICHI) add_yaku(s, MJ_Y_DRIICHI, 2);
    else if (f & MJ_W_RIICHI) add_yaku(s, MJ_Y_RIICHI, 1);
    if ((f & MJ_W_IPPATSU) && (f & MJ_W_RIICHI)) add_yaku(s, MJ_Y_IPPATSU, 1);
    if (menzen && (f & MJ_W_TSUMO)) add_yaku(s, MJ_Y_TSUMO, 1);
    if (f & MJ_W_HAITEI) add_yaku(s, MJ_Y_HAITEI, 1);
    if (f & MJ_W_HOUTEI) add_yaku(s, MJ_Y_HOUTEI, 1);
    if (f & MJ_W_RINSHAN) add_yaku(s, MJ_Y_RINSHAN, 1);
    if (f & MJ_W_CHANKAN) add_yaku(s, MJ_Y_CHANKAN, 1);
}

static void sum_han(mj_score *s)
{
    int i, h = 0;
    for (i = 0; i < s->nyaku; i++) h += s->yhan[i];
    s->han = (uint8_t)h;
}

/* one standard decomposition with the winning tile in group wg (4 = the pair) */
static void eval_std(ctx *x, int wg)
{
    const mj_win_in *in = x->in;
    const mj_rules *r = x->r;
    mj_score s;
    grp g[4];
    tileprops p;
    int i, j, n = 0, menzen = 1, tsumo = (in->flags & MJ_W_TSUMO) != 0;
    int nseq = 0, nkan = 0, nconc = 0, wait_fu = 0, ryanmen = 0, tanki = (wg == 4);
    int pk = x->pair, fu, ym = 0, hon;
    int sseq[4], ns = 0;

    memset(&s, 0, sizeof s);
    for (i = 0; i < in->nmeld; i++) {
        const mj_mk *m = &in->meld[i];
        g[n].k = m->kind;
        g[n].t = m->type == MJ_M_CHI ? G_SEQ : m->type == MJ_M_PON ? G_TRIP : G_KAN;
        g[n].open = m->type != MJ_M_ANKAN;
        g[n].conc = m->type == MJ_M_ANKAN;
        if (g[n].open) menzen = 0;
        n++;
    }
    for (i = 0; i < x->ns; i++) {
        g[n].k = x->set_k[i];
        g[n].t = x->set_t[i];
        g[n].open = 0;
        g[n].conc = 1;
        if (i == wg) {
            if (g[n].t == G_TRIP) {
                wait_fu = 0;               /* shanpon */
                if (!tsumo) g[n].conc = 0;  /* completed by ron: counted as open */
            } else {
                int lo = g[n].k, rk = lo % 9;
                if (in->win == lo + 1) wait_fu = 2;                     /* kanchan */
                else if ((in->win == lo && rk == 6) || (in->win == lo + 2 && rk == 0)) wait_fu = 2; /* penchan */
                else ryanmen = 1;
            }
        }
        n++;
    }
    if (tanki) wait_fu = 2;
    for (i = 0; i < 4; i++) {
        if (g[i].t == G_SEQ) { nseq++; sseq[ns++] = g[i].k; }
        else {
            if (g[i].t == G_KAN) nkan++;
            if (g[i].conc) nconc++;
        }
    }
    props(x->tot, &p);

    /* ---- yakuman of this shape ---- */
    ym = common_yakuman(x, &s, &p);
    {
        int dt = 0, wt = 0, wp = (pk >= MJ_E && pk < MJ_HAKU), term_only = !p.honors && !p.simples;
        for (i = 0; i < 4; i++) if (g[i].t != G_SEQ) {
            if (is_dragon(g[i].k)) dt++;
            else if (g[i].k >= MJ_E) wt++;
        }
        if (dt == 3) { add_yaku(&s, MJ_Y_DAISANGEN, 1); ym++; }
        if (wt == 4) { add_yaku(&s, MJ_Y_DAISUUSHII, 2); ym++; }
        else if (wt == 3 && wp) { add_yaku(&s, MJ_Y_SHOUSUUSHII, 1); ym++; }
        if (term_only) { add_yaku(&s, MJ_Y_CHINROUTOU, 1); ym++; }
        if (nconc == 4) {
            if (tanki) add_yaku(&s, MJ_Y_SUUANKOU_TANKI, 2); else add_yaku(&s, MJ_Y_SUUANKOU, 1);
            ym++;
        }
        if (nkan == 4) { add_yaku(&s, MJ_Y_SUUKANTSU, 1); ym++; }
        if (in->nmeld == 0 && one_suit(p.suits) && !p.honors) {
            /* chuuren: 1112345678999 + one */
            int sb = (p.suits == 1) ? 0 : (p.suits == 2) ? 9 : 18, ok = 1, pure = 1;
            static const uint8_t need[9] = {3, 1, 1, 1, 1, 1, 1, 1, 3};
            for (i = 0; i < 9; i++) {
                int c = x->tot[sb + i] - (sb + i == in->win);
                if (x->tot[sb + i] < need[i]) ok = 0;
                if (c != need[i]) pure = 0;
            }
            if (ok) {
                if (pure) add_yaku(&s, MJ_Y_CHUUREN9, 2); else add_yaku(&s, MJ_Y_CHUUREN, 1);
                ym++;
            }
        }
    }
    if (ym) {
        finish_yakuman(r, &s, ym);
        if (better(&s, &x->best)) x->best = s;
        return;
    }

    /* ---- normal yaku ---- */
    situational(in, &s, menzen);
    {
        int pinfu = menzen && nseq == 4 && ryanmen && !yakuhai_count(in, pk);
        if (pinfu) add_yaku(&s, MJ_Y_PINFU, 1);
        if (!p.honors && !p.terms && (menzen || r->kuitan)) add_yaku(&s, MJ_Y_TANYAO, 1);
        /* peikou: closed identical sequences */
        if (menzen) {
            int pairs = 0;
            uint8_t used[4] = {0, 0, 0, 0};
            for (i = 0; i < ns; i++) {
                if (used[i]) continue;
                for (j = i + 1; j < ns; j++)
                    if (!used[j] && sseq[j] == sseq[i]) { used[i] = used[j] = 1; pairs++; break; }
            }
            if (pairs == 2) add_yaku(&s, MJ_Y_RYANPEIKOU, 3);
            else if (pairs == 1) add_yaku(&s, MJ_Y_IIPEIKOU, 1);
        }
        for (i = 0; i < 4; i++) if (g[i].t != G_SEQ) {
            int k = g[i].k;
            if (k == MJ_HAKU) add_yaku(&s, MJ_Y_HAKU, 1);
            if (k == MJ_HATSU) add_yaku(&s, MJ_Y_HATSU, 1);
            if (k == MJ_CHUN) add_yaku(&s, MJ_Y_CHUN, 1);
            if (k == MJ_E + in->seat_wind) add_yaku(&s, MJ_Y_SEATWIND, 1);
            if (k == MJ_E + in->round_wind) add_yaku(&s, MJ_Y_ROUNDWIND, 1);
        }
        /* sanshoku, ittsu */
        {
            int found = 0, a, b;
            for (a = 0; a < ns && !found; a++) {
                int rk = sseq[a] % 9, m = 0;
                for (b = 0; b < ns; b++) if (sseq[b] % 9 == rk) m |= 1 << suit_of(sseq[b]);
                if (m == 7) found = 1;
            }
            if (found) add_yaku(&s, MJ_Y_SANSHOKU, menzen ? 2 : 1);
            found = 0;
            for (a = 0; a < 27 && !found; a += 9) {
                int m = 0;
                for (b = 0; b < ns; b++) {
                    if (sseq[b] == a) m |= 1;
                    if (sseq[b] == a + 3) m |= 2;
                    if (sseq[b] == a + 6) m |= 4;
                }
                if (m == 7) found = 1;
            }
            if (found) add_yaku(&s, MJ_Y_ITTSU, menzen ? 2 : 1);
            /* sanshoku doukou */
            found = 0;
            for (a = 0; a < 4 && !found; a++) {
                int m = 0, rk;
                if (g[a].t == G_SEQ || g[a].k >= 27) continue;
                rk = g[a].k % 9;
                for (b = 0; b < 4; b++)
                    if (g[b].t != G_SEQ && g[b].k < 27 && g[b].k % 9 == rk) m |= 1 << suit_of(g[b].k);
                if (m == 7) found = 1;
            }
            if (found) add_yaku(&s, MJ_Y_SANDOUKOU, 2);
        }
        /* chanta / junchan */
        if (nseq) {
            int all = mj_is_yaochu(pk);
            for (i = 0; i < 4 && all; i++) {
                if (g[i].t == G_SEQ) { if (g[i].k % 9 != 0 && g[i].k % 9 != 6) all = 0; }
                else if (!mj_is_yaochu(g[i].k)) all = 0;
            }
            if (all) {
                if (p.honors) add_yaku(&s, MJ_Y_CHANTA, menzen ? 2 : 1);
                else add_yaku(&s, MJ_Y_JUNCHAN, menzen ? 3 : 2);
            }
        }
        if (nseq == 0) add_yaku(&s, MJ_Y_TOITOI, 2);
        if (nconc == 3) add_yaku(&s, MJ_Y_SANANKOU, 2);
        if (nkan == 3) add_yaku(&s, MJ_Y_SANKANTSU, 2);
        {
            int dt = 0;
            for (i = 0; i < 4; i++) if (g[i].t != G_SEQ && is_dragon(g[i].k)) dt++;
            if (dt == 2 && is_dragon(pk)) add_yaku(&s, MJ_Y_SHOUSANGEN, 2);
        }
        if (!p.simples && p.honors && p.suits) add_yaku(&s, MJ_Y_HONROUTOU, 2);
        if (one_suit(p.suits)) {
            if (p.honors) add_yaku(&s, MJ_Y_HONITSU, menzen ? 3 : 2);
            else add_yaku(&s, MJ_Y_CHINITSU, menzen ? 6 : 5);
        }

        /* ---- fu ---- */
        if (pinfu) fu = tsumo ? 20 : 30;
        else {
            fu = 20;
            for (i = 0; i < 4; i++) {
                int v;
                if (g[i].t == G_SEQ) continue;
                v = g[i].t == G_TRIP ? 2 : 8;
                if (mj_is_yaochu(g[i].k)) v *= 2;
                if (g[i].conc) v *= 2;
                fu += v;
            }
            hon = yakuhai_count(in, pk);
            if (hon) {
                if (is_dragon(pk)) fu += 2;
                else fu += hon >= 2 ? r->double_wind_fu : 2;
            }
            fu += wait_fu;
            if (tsumo) fu += 2;
            else if (menzen) fu += 10;
            fu = (fu + 9) / 10 * 10;
            if (fu < 30) fu = 30;
        }
    }
    sum_han(&s);
    s.ok = s.han > 0;
    if (!s.ok) return;
    s.fu = (uint8_t)fu;
    count_dora(x, &s);
    s.base = base_points(r, &s);
    if (better(&s, &x->best)) x->best = s;
}

static void eval_all(ctx *x)
{
    int i, w = x->in->win;
    if (x->pair == w) eval_std(x, 4);
    for (i = 0; i < x->ns; i++) {
        int k = x->set_k[i];
        if (x->set_t[i] == G_TRIP ? k == w : (w >= k && w <= k + 2)) eval_std(x, i);
    }
}

static void split(ctx *x, int k)
{
    while (k < 34 && !x->c[k]) k++;
    if (k == 34) { if (x->ns == x->need) eval_all(x); return; }
    if (x->ns >= x->need) return;
    if (x->c[k] >= 3) {
        x->c[k] -= 3; x->set_t[x->ns] = G_TRIP; x->set_k[x->ns] = (uint8_t)k; x->ns++;
        split(x, k);
        x->ns--; x->c[k] += 3;
    }
    if (k < 27 && k % 9 <= 6 && x->c[k + 1] && x->c[k + 2]) {
        x->c[k]--; x->c[k + 1]--; x->c[k + 2]--;
        x->set_t[x->ns] = G_SEQ; x->set_k[x->ns] = (uint8_t)k; x->ns++;
        split(x, k);
        x->ns--; x->c[k]++; x->c[k + 1]++; x->c[k + 2]++;
    }
}

static void eval_chiitoi(ctx *x)
{
    const mj_win_in *in = x->in;
    mj_score s;
    tileprops p;
    int ym;
    memset(&s, 0, sizeof s);
    props(x->tot, &p);
    ym = common_yakuman(x, &s, &p);
    if (ym) { finish_yakuman(x->r, &s, ym); if (better(&s, &x->best)) x->best = s; return; }
    situational(in, &s, 1);
    add_yaku(&s, MJ_Y_CHIITOI, 2);
    if (!p.honors && !p.terms) add_yaku(&s, MJ_Y_TANYAO, 1);
    if (!p.simples && p.honors && p.suits) add_yaku(&s, MJ_Y_HONROUTOU, 2);
    if (one_suit(p.suits)) {
        if (p.honors) add_yaku(&s, MJ_Y_HONITSU, 3); else add_yaku(&s, MJ_Y_CHINITSU, 6);
    }
    sum_han(&s);
    s.ok = 1;
    s.fu = 25;
    count_dora(x, &s);
    s.base = base_points(x->r, &s);
    if (better(&s, &x->best)) x->best = s;
}

static void eval_kokushi(ctx *x)
{
    mj_score s;
    tileprops p;
    int ym;
    memset(&s, 0, sizeof s);
    props(x->tot, &p);
    ym = common_yakuman(x, &s, &p);
    if (x->in->closed[x->in->win] == 2) add_yaku(&s, MJ_Y_KOKUSHI13, 2);
    else add_yaku(&s, MJ_Y_KOKUSHI, 1);
    finish_yakuman(x->r, &s, ym + 1);
    if (better(&s, &x->best)) x->best = s;
}

int mj_score_hand(const mj_rules *r, const mj_win_in *in, mj_score *out)
{
    ctx x;
    int i, k, n = 0;
    memset(&x, 0, sizeof x);
    x.r = r;
    x.in = in;
    memcpy(x.tot, in->closed, MJ_NKIND);
    for (k = 0; k < 34; k++) n += in->closed[k];
    for (i = 0; i < in->nmeld; i++) {
        const mj_mk *m = &in->meld[i];
        if (m->type == MJ_M_CHI) { x.tot[m->kind]++; x.tot[m->kind + 1]++; x.tot[m->kind + 2]++; }
        else x.tot[m->kind] += (m->type == MJ_M_PON) ? 3 : 4;
    }
    if (n + 3 * in->nmeld != 14 || !in->closed[in->win]) { out->ok = 0; return 0; }
    x.need = (uint8_t)(4 - in->nmeld);
    memcpy(x.c, in->closed, MJ_NKIND);
    for (k = 0; k < 34; k++) {
        if (x.c[k] < 2) continue;
        x.c[k] -= 2; x.pair = (uint8_t)k; x.ns = 0;
        split(&x, 0);
        x.c[k] += 2;
    }
    if (in->nmeld == 0) {
        int pairs = 0, single = 0, kinds = 0;
        static const uint8_t y[13] = {0, 8, 9, 17, 18, 26, 27, 28, 29, 30, 31, 32, 33};
        for (k = 0; k < 34; k++) { if (in->closed[k] == 2) pairs++; else if (in->closed[k]) single++; }
        if (pairs == 7 && !single) eval_chiitoi(&x);
        for (k = 0; k < 13; k++) if (in->closed[y[k]]) kinds++;
        if (kinds == 13) eval_kokushi(&x);
    }
    *out = x.best;
    return out->ok;
}

static int32_t up100(int32_t v) { return (v + 99) / 100 * 100; }

void mj_payment(int32_t base, int dealer, int honba, mj_pay *out)
{
    if (dealer) {
        out->ron = up100(base * 6) + 300 * honba;
        out->tsumo_dealer = 0;
        out->tsumo_other = up100(base * 2) + 100 * honba;
    } else {
        out->ron = up100(base * 4) + 300 * honba;
        out->tsumo_dealer = up100(base * 2) + 100 * honba;
        out->tsumo_other = up100(base) + 100 * honba;
    }
}

int32_t mj_pay_total(const mj_pay *p, int dealer, int tsumo)
{
    if (!tsumo) return p->ron;
    return dealer ? 3 * p->tsumo_other : p->tsumo_dealer + 2 * p->tsumo_other;
}

const char *mj_yaku_name(int y)
{
    static const char *const n[MJ_Y_COUNT] = {
        "riichi", "ippatsu", "menzen tsumo", "pinfu", "iipeikou", "tanyao",
        "haku", "hatsu", "chun", "seat wind", "round wind",
        "haitei", "houtei", "rinshan", "chankan",
        "double riichi", "chiitoitsu", "sanshoku", "ittsu", "chanta", "toitoi",
        "sanankou", "sanshoku doukou", "sankantsu", "shousangen", "honroutou",
        "ryanpeikou", "honitsu", "junchan", "chinitsu",
        "kokushi", "kokushi 13-wait", "suuankou", "suuankou tanki",
        "daisangen", "shousuushii", "daisuushii", "tsuuiisou", "chinroutou",
        "ryuuiisou", "chuuren", "junsei chuuren", "suukantsu", "tenhou", "chiihou",
        "dora", "ura dora", "aka dora"};
    return (y >= 0 && y < MJ_Y_COUNT) ? n[y] : "?";
}
