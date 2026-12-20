/* SPDX-License-Identifier: MIT */
/* M3: a rule-based CPU player. It reads only its view (own hand + public information).
 * Discard: lowest shanten, then most unseen ukeire, then honours/terminals first.
 * Riichi when it can; always wins; pon only yakuhai; ankan only if the shanten stays;
 * against a riichi while not tenpai: genbutsu, then suji, then honours with 3 visible. */
#include <string.h>
#include "mj.h"

/* ---- shanten ----
 * Each suit (and the honours) alone: tbl[m][p] = the most partial sets (taatsu) with m sets and
 * p pairs (-1: not possible). The parts are then put together: shanten = 8 - 2m - min(t, 4 - m) - p. */
typedef int8_t stab[5][2];

static void part_dfs(uint8_t *c, int n, int honors, int k, int m, int t, int p, stab tb)
{
    while (k < n && !c[k]) k++;
    if (k == n) {
        if (t > 8) t = 8;
        if (m <= 4 && tb[m][p] < t) tb[m][p] = (int8_t)t;
        return;
    }
    if (c[k] >= 3 && m < 4) { c[k] -= 3; part_dfs(c, n, honors, k, m + 1, t, p, tb); c[k] += 3; }
    if (!honors && k <= 6 && c[k + 1] && c[k + 2] && m < 4) {
        c[k]--; c[k + 1]--; c[k + 2]--;
        part_dfs(c, n, honors, k, m + 1, t, p, tb);
        c[k]++; c[k + 1]++; c[k + 2]++;
    }
    if (c[k] >= 2) {
        c[k] -= 2;
        if (!p) part_dfs(c, n, honors, k, m, t, 1, tb);
        part_dfs(c, n, honors, k, m, t + 1, p, tb);
        c[k] += 2;
    }
    if (!honors && k <= 7 && c[k + 1]) { c[k]--; c[k + 1]--; part_dfs(c, n, honors, k, m, t + 1, p, tb); c[k]++; c[k + 1]++; }
    if (!honors && k <= 6 && c[k + 2]) { c[k]--; c[k + 2]--; part_dfs(c, n, honors, k, m, t + 1, p, tb); c[k]++; c[k + 2]++; }
    {   /* the copies of k left over stay single (the options above already took some of them) */
        uint8_t save = c[k];
        c[k] = 0;
        part_dfs(c, n, honors, k + 1, m, t, p, tb);
        c[k] = save;
    }
}

static void part_table(const uint8_t *c0, int part, stab tb)
{
    uint8_t c[9];
    int n = part == 3 ? 7 : 9;
    memcpy(c, c0 + part * 9, (uint32_t)n);
    memset(tb, -1, sizeof(stab));
    part_dfs(c, n, part == 3, 0, 0, 0, 0, tb);
}

static int combine(stab *tb, int nmeld)
{
    int8_t cur[5][2], nx[5][2];
    int i, m, p, a, b, best = 8;
    memset(cur, -1, sizeof cur);
    if (nmeld > 4) nmeld = 4;
    cur[nmeld][0] = 0;
    for (i = 0; i < 4; i++) {
        memset(nx, -1, sizeof nx);
        for (m = 0; m <= 4; m++) for (p = 0; p < 2; p++) {
            if (cur[m][p] < 0) continue;
            for (a = 0; a + m <= 4; a++) for (b = 0; b + p < 2; b++) {
                int t;
                if (tb[i][a][b] < 0) continue;
                t = cur[m][p] + tb[i][a][b];
                if (t > nx[m + a][p + b]) nx[m + a][p + b] = (int8_t)t;
            }
        }
        memcpy(cur, nx, sizeof cur);
    }
    for (m = 0; m <= 4; m++) for (p = 0; p < 2; p++) {
        int t = cur[m][p], v;
        if (t < 0) continue;
        if (t > 4 - m) t = 4 - m;
        v = 8 - 2 * m - t - p;
        if (v < best) best = v;
    }
    return best;
}

static int special(const uint8_t *c, int nmeld)
{
    static const uint8_t y[13] = {0, 8, 9, 17, 18, 26, 27, 28, 29, 30, 31, 32, 33};
    int k, pairs = 0, kinds = 0, yk = 0, yp = 0, s, best = 8;
    if (nmeld) return 8;
    for (k = 0; k < 34; k++) if (c[k]) { kinds++; if (c[k] >= 2) pairs++; }
    s = 6 - pairs + (kinds < 7 ? 7 - kinds : 0);
    if (s < best) best = s;
    for (k = 0; k < 13; k++) if (c[y[k]]) { yk++; if (c[y[k]] >= 2) yp = 1; }
    s = 13 - yk - yp;
    return s < best ? s : best;
}

int mj_shanten(const uint8_t c[MJ_NKIND], int nmeld)
{
    stab tb[4];
    int i, a, b;
    for (i = 0; i < 4; i++) part_table(c, i, tb[i]);
    a = combine(tb, nmeld);
    b = special(c, nmeld);
    return a < b ? a : b;
}

/* ---- the view ---- */
typedef struct {
    uint8_t c[MJ_NKIND];      /* own closed hand */
    uint8_t seen[MJ_NKIND];   /* own hand + everything public */
    int nmeld;
} cview;

static void read_view(const mj_view *v, cview *x)
{
    int p, i, j;
    memset(x, 0, sizeof *x);
    for (i = 0; i < v->nhand; i++) x->c[MJ_KIND(v->hand[i])]++;
    memcpy(x->seen, x->c, MJ_NKIND);
    for (p = 0; p < 4; p++) {
        for (i = 0; i < v->nriver[p]; i++)
            if (!(v->rflag[p][i] & MJ_RF_CALLED)) x->seen[MJ_KIND(v->river[p][i])]++;
        for (i = 0; i < v->nmeld[p]; i++)
            for (j = 0; j < v->meld[p][i].n; j++) x->seen[MJ_KIND(v->meld[p][i].tiles[j])]++;
    }
    for (i = 0; i < v->ndora; i++) x->seen[MJ_KIND(v->dora_ind[i])]++;
    x->nmeld = v->nmeld[v->seat];
}

static int near(const uint8_t *c, int k)
{
    int d;
    if (c[k]) return 1;
    if (k >= 27) return 0;
    for (d = -2; d <= 2; d++) {
        int j = k + d;
        if (d && j >= 0 && j < 27 && j / 9 == k / 9 && c[j]) return 1;
    }
    return 0;
}

/* unseen tiles that lower the shanten (sh) of the 3n+1 hand c: only the suit of the added
 * tile is worked out again */
static int ukeire(cview *x, int sh)
{
    stab tb[4], save;
    int k, n = 0, i;
    for (i = 0; i < 4; i++) part_table(x->c, i, tb[i]);
    for (k = 0; k < 34; k++) {
        int left = 4 - x->seen[k], part = k < 27 ? k / 9 : 3, s;
        if (left <= 0 || !near(x->c, k)) continue;
        x->c[k]++;
        memcpy(save, tb[part], sizeof save);
        part_table(x->c, part, tb[part]);
        s = combine(tb, x->nmeld);
        i = special(x->c, x->nmeld);
        if (i < s) s = i;
        memcpy(tb[part], save, sizeof save);
        x->c[k]--;
        if (s < sh) n += left;
    }
    return n;
}

/* the discard choices of acts (kinds), cost = shanten, then -ukeire, then non-yaochu last;
 * ukeire only for the kinds at the lowest shanten */
static int32_t discard_cost(cview *x, int k)
{
    int sh, u;
    x->c[k]--;
    sh = mj_shanten(x->c, x->nmeld);
    u = ukeire(x, sh);
    x->c[k]++;
    return (int32_t)sh * 100000 - u * 4 + (k >= 27 ? 0 : mj_is_yaochu(k) ? 1 : 2);
}

static int pick(cview *x, const mj_action *a, int n, int type, int (*keep)(const mj_view *, const cview *, int, int),
                const mj_view *v, int arg)
{
    int i, best = -1, minsh = 99;
    int8_t sh[64];
    int32_t bc = 0x7FFFFFFF;
    for (i = 0; i < n && i < 64; i++) {
        int k;
        sh[i] = 99;
        if (a[i].type != type || (keep && !keep(v, x, MJ_KIND(a[i].tile), arg))) continue;
        k = MJ_KIND(a[i].tile);
        x->c[k]--;
        sh[i] = (int8_t)mj_shanten(x->c, x->nmeld);
        x->c[k]++;
        if (sh[i] < minsh) minsh = sh[i];
    }
    if (minsh == 99) return -1;                         /* no action of that type */
    for (i = 0; i < n && i < 64; i++) {
        int32_t c;
        if (sh[i] != minsh) continue;
        c = discard_cost(x, MJ_KIND(a[i].tile));
        if (c < bc) { bc = c; best = i; }
    }
    return best;
}

/* ---- defence ---- */
static int in_river(const mj_view *v, int p, int k)
{
    int i;
    for (i = 0; i < v->nriver[p]; i++) if (MJ_KIND(v->river[p][i]) == k) return 1;
    return 0;
}

static int suji_vs(const mj_view *v, int p, int k)
{
    int r;
    if (k >= 27) return 0;
    r = k % 9;
    if (r <= 2) return in_river(v, p, k + 3);
    if (r >= 6) return in_river(v, p, k - 3);
    return in_river(v, p, k - 3) && in_river(v, p, k + 3);
}

/* 0 genbutsu, 1 suji, 2 honour with 3 visible, 3 none */
static int safety(const mj_view *v, const cview *x, int k)
{
    int p, cls = 0;
    for (p = 0; p < 4; p++) {
        int c;
        if (p == v->seat || !v->riichi[p]) continue;
        if (in_river(v, p, k)) c = 0;
        else if (suji_vs(v, p, k)) c = 1;
        else if (k >= 27 && x->seen[k] >= 3) c = 2;
        else c = 3;
        if (c > cls) cls = c;
    }
    return cls;
}

static int is_yakuhai(const mj_view *v, int k)
{
    return k >= MJ_HAKU || k == MJ_E + ((v->seat - v->dealer) & 3) || k == MJ_E + v->round_wind;
}

static int safe_class(const mj_view *v, const cview *x, int k, int cls)
{
    return safety(v, x, k) == cls;
}

int mj_cpu_choose(const mj_view *v, const mj_action *a, int n)
{
    cview x;
    int i, best, pass = 0, threat = 0;
    read_view(v, &x);
    for (i = 0; i < n; i++) if (a[i].type == MJ_A_TSUMO || a[i].type == MJ_A_RON) return i;
    for (i = 0; i < n; i++) if (a[i].type == MJ_A_PASS) pass = i;
    if (v->phase == MJ_PH_CALL) {
        for (i = 0; i < n; i++)
            if (a[i].type == MJ_A_PON && is_yakuhai(v, MJ_KIND(a[i].tile))) return i;
        return pass;
    }
    best = pick(&x, a, n, MJ_A_RIICHI, 0, v, 0);           /* riichi when it can */
    if (best >= 0) return best;
    {
        int s14 = mj_shanten(x.c, x.nmeld);
        for (i = 0; i < n; i++) {                          /* ankan when the shanten stays */
            int k, s;
            if (a[i].type != MJ_A_ANKAN) continue;
            k = a[i].t1;
            x.c[k] -= 4;
            s = mj_shanten(x.c, x.nmeld + 1);
            x.c[k] += 4;
            if (s <= s14) return i;
        }
        for (i = 0; i < 4; i++) if (i != v->seat && v->riichi[i]) threat = 1;
        if (threat && s14 > 0) {                            /* defence: genbutsu, suji, honours */
            int cls;
            for (cls = 0; cls < 3; cls++) {
                best = pick(&x, a, n, MJ_A_DISCARD, safe_class, v, cls);
                if (best >= 0) return best;
            }
        }
    }
    best = pick(&x, a, n, MJ_A_DISCARD, 0, v, 0);
    return best >= 0 ? best : pass;
}

static int cpu_choose(mj_player *self, const mj_view *v, const mj_action *a, int n)
{
    (void)self;
    return mj_cpu_choose(v, a, n);
}

void mj_cpu_player(mj_player *p)
{
    p->choose = cpu_choose;
    p->state = 0;
}
