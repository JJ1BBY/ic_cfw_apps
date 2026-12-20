/* SPDX-License-Identifier: MIT */
/* Winning-shape checks and waits. */
#include <string.h>
#include "mj.h"

int mj_is_yaochu(int k)
{
    if (k >= 27) return 1;
    k %= 9;
    return k == 0 || k == 8;
}

int mj_dora_of(int k)
{
    if (k < 27) return (k % 9 == 8) ? k - 8 : k + 1;
    if (k < 31) return k == 30 ? 27 : k + 1;
    return k == 33 ? 31 : k + 1;
}

/* The tiles split into sets only (no pair). For the lowest kind with count c: if c >= 3 a
 * triplet can always be taken (three equal sequences are the same tiles as three triplets),
 * what is left must start sequences. */
static int sets_only(uint8_t *c)
{
    int s, i;
    for (i = 27; i < 34; i++)
        if (c[i] % 3) return 0;
    for (s = 0; s < 27; s += 9) {
        uint8_t t[9];
        memcpy(t, c + s, 9);
        for (i = 0; i < 9; i++) {
            if (t[i] >= 3) t[i] -= 3;
            if (t[i]) {
                uint8_t n = t[i];
                if (i > 6 || t[i + 1] < n || t[i + 2] < n) return 0;
                t[i + 1] -= n; t[i + 2] -= n; t[i] = 0;
            }
        }
    }
    return 1;
}

static int is_kokushi(const uint8_t *c)
{
    static const uint8_t y[13] = {0, 8, 9, 17, 18, 26, 27, 28, 29, 30, 31, 32, 33};
    int i, pair = 0, n = 0;
    for (i = 0; i < 34; i++) n += c[i];
    if (n != 14) return 0;
    for (i = 0; i < 13; i++) {
        if (!c[y[i]]) return 0;
        if (c[y[i]] == 2) pair++;
    }
    return pair == 1;
}

static int is_chiitoi(const uint8_t *c)
{
    int i, p = 0;
    for (i = 0; i < 34; i++) {
        if (c[i] == 2) p++;
        else if (c[i]) return 0;
    }
    return p == 7;
}

int mj_agari(const uint8_t c0[MJ_NKIND])
{
    uint8_t c[MJ_NKIND];
    int p;
    memcpy(c, c0, MJ_NKIND);
    for (p = 0; p < 34; p++) {
        if (c[p] < 2) continue;
        c[p] -= 2;
        if (sets_only(c)) return 1;
        c[p] += 2;
    }
    return is_chiitoi(c0) || is_kokushi(c0);
}

int mj_waits(const uint8_t c0[MJ_NKIND], const uint8_t own[MJ_NKIND], uint8_t w[5])
{
    uint8_t c[MJ_NKIND];
    int k, n = 0;
    memcpy(c, c0, MJ_NKIND);
    memset(w, 0, 5);
    for (k = 0; k < 34; k++) {
        if (own[k] >= 4) continue;
        c[k]++;
        if (mj_agari(c)) { w[k >> 3] |= (uint8_t)(1 << (k & 7)); n++; }
        c[k]--;
    }
    return n;
}
