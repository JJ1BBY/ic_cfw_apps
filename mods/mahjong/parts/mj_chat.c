/* SPDX-License-Identifier: MIT */
/* The chat lines on the air: mj_chat.h. Portable C as mj_net.c (memcpy and memset only). */
#include <string.h>
#include "mj_chat.h"

const char *const mjc_phrase[MJC_PHRASES] = {
    "\326\333\274\270", "\305\262\275!", "\265\322\303\336\304\263",                 /* yoroshiku, nice!, omedetou */
    "\261\330\266\336\304\263", "\317\262\257\300", "\301\256\257\304\317\257\303",     /* arigatou, maitta, chotto matte */
    "QRM \303\336\275", "\265\302\266\332\273\317", "73"};                             /* QRM desu, otsukaresama */

static const char B32[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
static int b32v(char c)
{
    int i;
    for (i = 0; i < 32; i++) if (B32[i] == c) return i;
    return -1;
}
static int len_of(const char *s) { int n = 0; while (s[n]) n++; return n; }
static int same(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

/* a character <-> 7 bits; 127: none */
static uint32_t enc(uint8_t c)
{
    if (c >= 'a' && c <= 'z') c = (uint8_t)(c - 32);
    return c >= 0x20 && c < 0x60 ? c - 0x20u : c >= 0xA1 && c < 0xE0 ? c - 0xA1u + 64u : '?' - 0x20u;
}
static char dec(uint32_t v) { return (char)(v < 64 ? v + 0x20 : v < 127 ? v - 64 + 0xA1 : '?'); }

static void crc4(const mjn *n, const char *l, int len, char o[4])
{
    uint32_t c = 0xFFFF;
    int i, k;
    for (i = -2; i < len; i++) {
        c ^= (uint32_t)(i == -2 ? n->table >> 8 & 0xFF : i == -1 ? n->table & 0xFF : (uint8_t)l[i]) << 8;
        for (k = 0; k < 8; k++) c = (c & 0x8000 ? (c << 1) ^ 0x1021 : c << 1) & 0xFFFF;
    }
    for (i = 3; i >= 0; i--) { o[i] = B32[c & 31]; c >>= 5; }
}

static int onlooker(const mjn *n) { return n->role == MJN_WATCH; }

/* can this station's line be understood now: it has a seat, or follows a table */
static int at_table(const mjn *n)
{
    if (onlooker(n)) return n->watching != 0;
    return n->seat < 4 && (n->state == MJN_S_PLAY || n->state == MJN_S_OVER || n->state == MJN_S_OUT);
}

int mjc_line(const mjc *c, const mjn *n, char *o, int max)
{
    int p = 0, i, k, len = len_of(c->out), code = 0;
    if (c->st != MJC_WAIT || !len || !at_table(n)) return 0;
    for (i = 0; i < MJC_PHRASES; i++) if (same(c->out, mjc_phrase[i])) code = i + 1;
    k = onlooker(n) ? 2 + 1 + len_of(n->call[0]) + 3 : 2;
    if (k + 1 + (code ? 0 : (7 * len + 4) / 5) + 4 > max) return 0;
    if (onlooker(n)) {
        o[p++] = 'U';
        o[p++] = B32[c->ser & 31];
        k = len_of(n->call[0]);
        o[p++] = B32[k];
        memcpy(o + p, n->call[0], (unsigned)k); p += k;
        o[p++] = B32[n->tag[0] >> 10 & 31]; o[p++] = B32[n->tag[0] >> 5 & 31]; o[p++] = B32[n->tag[0] & 31];
    } else {
        o[p++] = 'T';
        o[p++] = B32[n->seat << 3 | (c->ser & 7)];
    }
    o[p++] = B32[code ? code : 9 + len];
    if (!code) {
        uint32_t acc = 0;
        int nb = 0;
        for (i = 0; i < len; i++) {
            acc = acc << 7 | enc((uint8_t)c->out[i]);
            for (nb += 7; nb >= 5; nb -= 5) o[p++] = B32[acc >> (nb - 5) & 31];
        }
        if (nb) o[p++] = B32[acc << (5 - nb) & 31];
    }
    crc4(n, o, p, o + p);
    return p + 4;
}

void mjc_heard(mjc *c, const mjn *n, const char *l, int len)
{
    char crc[4], call[MJN_CALL + 1], t[MJC_TEXT + 1];
    int p = 2, i, v, code, kind = l[0] == 'U' ? MJC_ONLOOKER : MJC_PLAYER, seat = 0, k;
    call[0] = 0;
    if (len < 7 || len > MJC_MAXLINE || (l[0] != 'T' && l[0] != 'U') || !at_table(n)) return;
    crc4(n, l, len - 4, crc);
    for (i = 0; i < 4; i++) if (crc[i] != l[len - 4 + i]) { c->n_bad++; return; }
    len -= 4;
    if ((v = b32v(l[1])) < 0) return;
    if (kind == MJC_ONLOOKER) {
        k = b32v(l[p++]);
        if (k < 1 || k > MJN_CALL || p + k + 3 >= len) return;
        for (i = 0; i < k; i++) call[i] = l[p + i];
        call[k] = 0;
        p += k + 3;
    } else {
        seat = v >> 3;
        v &= 7;
        if (seat > 3 || (!onlooker(n) && seat == n->seat)) return;
        k = n->call_of[seat];
        for (i = 0; i < 4 && onlooker(n); i++)   /* an onlooker that did not hear who sits where */
            if (i != seat && !(n->cpu >> i & 1) && n->call_of[i] == k) k = 4;
        if (k < n->ncall && k < 4) memcpy(call, n->call[k], sizeof call);
    }
    code = b32v(l[p++]);
    if (code >= 1 && code <= MJC_PHRASES) {
        const char *q = mjc_phrase[code - 1];
        if (p != len) return;
        memcpy(t, q, (unsigned)len_of(q) + 1u);
    } else {
        uint32_t acc = 0;
        int nb = 0, m = code - 9, d;
        if (m < 1 || m > MJC_TEXT || len - p != (7 * m + 4) / 5) return;
        for (i = 0; i < m; i++) {
            while (nb < 7) { if ((d = b32v(l[p++])) < 0) return; acc = acc << 5 | (uint32_t)d; nb += 5; }
            nb -= 7;
            t[i] = dec(acc >> nb & 127);
        }
        t[m] = 0;
    }
    if (c->text[0] && c->kind == kind && c->seat == seat && c->rser == v && same(c->name, call) && same(c->text, t)) return;   /* the second copy */
    memcpy(c->text, t, sizeof t);
    memcpy(c->name, call, sizeof call);
    c->kind = (uint8_t)kind;
    c->seat = (uint8_t)seat;
    c->rser = (uint8_t)v;
    c->n_heard++;
    c->ver++;
}

static void show_mine(mjc *c, int kind)
{
    memcpy(c->text, c->out, sizeof c->text);
    c->name[0] = 0;
    c->kind = (uint8_t)kind;
    c->ver++;
}

void mjc_say(mjc *c, const char *s)
{
    int i;
    for (i = 0; i < MJC_TEXT && s[i]; i++) c->out[i] = s[i];
    c->out[i] = 0;
    if (!i) return;
    c->ser++;
    c->st = MJC_WAIT;
    c->tries = 0;
    c->n_say++;
    show_mine(c, MJC_MINE);
}

void mjc_gone(mjc *c) { c->st = MJC_AIR; }

void mjc_init(mjc *c, mjn *n)
{
    memset(c, 0, sizeof *c);
    c->ser = (uint8_t)(n->tag[0] >> 3);
    c->quiet_at = n->last_now;
    c->next_alone = n->last_now;
    c->quiet_need = MJC_QUIET;
    n->chat = c;
}

int mjc_poll(mjc *c, mjn *n, uint32_t now, int heard)
{
    if (heard) {
        uint32_t x = n->rng;
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        c->quiet_at = now;
        c->quiet_need = MJC_QUIET + (x ^ now * 2654435761u) % MJC_QUIET_MORE;
    }
    if (c->st == MJC_AIR) {
        int r = n->link.tx_result ? n->link.tx_result(n->link.ctx) : 1;
        if (r > 0) { c->st = MJC_IDLE; c->n_sent++; show_mine(c, MJC_MINE_SENT); }
        else if (r < 0) {
            c->next_alone = now + MJC_AGAIN;
            c->st = MJC_WAIT;
            if (++c->tries >= MJC_TRIES) {
                c->st = MJC_IDLE;
                c->n_failed++;
                if (c->kind == MJC_MINE) { c->kind = MJC_MINE_FAILED; c->ver++; }
            }
        }
        return 0;
    }
    /* On its own: an onlooker, who sends nothing else; a player when no line of its own is about to
     * come (a hand's result is shown - the table is in the next hand by then, waiting for people to
     * look up from it -, the game is over, the CPU plays its seat). In a hand a player's line goes
     * with its next one. Quiet for so long means a person is thinking: the
     * answers the stations give by themselves come within moments. */
    if (c->st != MJC_WAIT || heard || !at_table(n) || now - c->quiet_at < c->quiet_need || (int32_t)(now - c->next_alone) < 0) return 0;
    return onlooker(n) || c->rest || n->state != MJN_S_PLAY || n->pst == 0 || n->pst == 3 || (n->subst >> n->seat & 1);
}
