/* SPDX-License-Identifier: MIT */
/* A receive-only IGate's rules (aprs_gate.h). */
#include "aprs_gate.h"

#define DUP_S 30u
#define LINE_MAX 510u                         /* 512 with CR LF */

void aprs_gate_init(struct aprs_gate *g, const char *call)
{
    char *z = (char *)g;
    for (uint32_t i = 0; i < sizeof *g; i++)
        z[i] = 0;
    for (uint32_t i = 0; call && call[i] && i + 1u < sizeof g->call; i++)
        g->call[i] = call[i] >= 'a' && call[i] <= 'z' ? (char)(call[i] - 32) : call[i];
}

static int eq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

/* a header word (without SSID and '*') is one of the four */
static int blocked(const char *w, uint32_t n)
{
    static const char *const no[] = {"TCPIP", "TCPXX", "NOGATE", "RFONLY"};
    for (uint32_t k = 0; k < 4u; k++) {
        uint32_t i = 0;
        while (i < n && no[k][i] && w[i] == no[k][i])
            i++;
        if (i == n && !no[k][i])
            return 1;
    }
    return 0;
}

static uint32_t append(char *out, uint32_t k, uint32_t max, const char *s, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        if (k < max)
            out[k] = s[i];
        k++;
    }
    return k;
}

static uint32_t slen(const char *s)
{
    uint32_t n = 0;
    while (s[n])
        n++;
    return n;
}

static uint32_t hash(const char *s, uint32_t n, uint32_t h)
{
    for (uint32_t i = 0; i < n; i++)
        h = (h ^ (uint8_t)s[i]) * 16777619u;
    return h;
}

static uint32_t refuse(struct aprs_gate *g, uint32_t why)
{
    g->count[why]++;
    return 0;
}

uint32_t aprs_gate_line(struct aprs_gate *g, const struct aprs_ax25 *x, uint32_t now_s, char *out, uint32_t max)
{
    char src[10], dst[10], w[10];
    uint32_t data_n = x->info_len;
    const char *data = (const char *)x->info;
    aprs_call_text(&x->a[1], src);
    aprs_call_text(&x->a[0], dst);
    if (g->call[0] && eq(src, g->call))
        return refuse(g, GATE_OWN);
    for (uint32_t i = 2; i < x->naddr; i++)
        if (blocked(x->a[i].call, slen(x->a[i].call)))
            return refuse(g, GATE_NOGATE);
    while (data_n && (data[data_n - 1u] == '\r' || data[data_n - 1u] == '\n'))
        data_n--;
    if (!data_n)
        return refuse(g, GATE_EMPTY);
    for (uint32_t i = 0; i < data_n; i++)
        if (data[i] == '\r' || data[i] == '\n' || data[i] == 0)
            return refuse(g, GATE_CTRL);
    if (data[0] == '?')
        return refuse(g, GATE_QUERY);
    uint32_t k = 0;
    const char *dup_s = src, *dup_d = dst, *dup_i = data;
    uint32_t dup_sn = slen(src), dup_dn = 0, dup_in = data_n;
    while (dst[dup_dn] && dst[dup_dn] != '-')
        dup_dn++;
    if (data[0] == '}') {
        /* third party: "SRC>DEST,PATH:data" inside; its header must not have TCPIP or TCPXX */
        const char *in = data + 1;
        const uint32_t in_n = data_n - 1u;
        uint32_t colon = 0, gt = 0;
        while (colon < in_n && in[colon] != ':')
            colon++;
        while (gt < colon && in[gt] != '>')
            gt++;
        if (colon >= in_n || gt == 0 || gt >= colon)
            return refuse(g, GATE_3RD_BAD);
        /* the header's words, split at '>' and ',' (SSID and '*' left out of the test) */
        for (uint32_t a = 0; a < colon;) {
            uint32_t e = a;
            while (e < colon && in[e] != ',' && in[e] != '>')
                e++;
            uint32_t m = 0;
            while (a + m < e && in[a + m] != '-' && in[a + m] != '*' && m < sizeof w - 1u) {
                w[m] = in[a + m];
                m++;
            }
            if ((m == 5u && ((w[0] == 'T' && w[1] == 'C' && w[2] == 'P' && w[3] == 'I' && w[4] == 'P')
                             || (w[0] == 'T' && w[1] == 'C' && w[2] == 'P' && w[3] == 'X' && w[4] == 'X'))))
                return refuse(g, GATE_3RD_NET);
            a = e + 1u;
        }
        if (colon + 1u >= in_n)
            return refuse(g, GATE_EMPTY);
        /* the inner packet, with ,qAO,CALL at the end of its header */
        k = append(out, k, max, in, colon);
        k = append(out, k, max, ",qAO,", 5);
        k = append(out, k, max, g->call, slen(g->call));
        k = append(out, k, max, in + colon, in_n - colon);
        dup_s = in;
        dup_sn = gt;
        dup_d = in + gt + 1;
        dup_dn = 0;
        while (gt + 1u + dup_dn < colon && dup_d[dup_dn] != ',' && dup_d[dup_dn] != '-')
            dup_dn++;
        dup_i = in + colon + 1;
        dup_in = in_n - colon - 1u;
    } else {
        k = append(out, k, max, src, slen(src));
        k = append(out, k, max, ">", 1);
        k = append(out, k, max, dst, slen(dst));
        /* the path as heard, '*' after the last digipeater that has repeated it */
        uint32_t last = 0;
        for (uint32_t i = 2; i < x->naddr; i++)
            if (x->a[i].h)
                last = i;
        for (uint32_t i = 2; i < x->naddr; i++) {
            k = append(out, k, max, ",", 1);
            const uint32_t m = aprs_call_text(&x->a[i], w);
            k = append(out, k, max, w, m);
            if (i == last)
                k = append(out, k, max, "*", 1);
        }
        k = append(out, k, max, ",qAO,", 5);
        k = append(out, k, max, g->call, slen(g->call));
        k = append(out, k, max, ":", 1);
        k = append(out, k, max, data, data_n);
    }
    if (k > LINE_MAX || k >= max)
        return refuse(g, GATE_LONG);
    /* the same packet within 30 s: once */
    const uint32_t h = hash(dup_i, dup_in, hash(dup_d, dup_dn, hash(dup_s, dup_sn, 2166136261u) ^ 0x3Eu) ^ 0x3Au);
    for (uint32_t i = 0; i < g->dup_n && i < APRS_GATE_DUPS; i++)
        if (g->dup_hash[i] == h && now_s - g->dup_t[i] < DUP_S)
            return refuse(g, GATE_DUP);
    g->dup_hash[g->dup_n % APRS_GATE_DUPS] = h;
    g->dup_t[g->dup_n % APRS_GATE_DUPS] = now_s;
    g->dup_n++;
    g->count[GATE_OK]++;
    out[k] = 0;
    return k;
}
