/* SPDX-License-Identifier: MIT */
/* APRS transmit, the sound side: see aprs_tx.h. */
#include "aprs_tx.h"
#include "aprs_rx.h"                        /* aprs_fcs */

static const int16_t sine[256] = {0, 402, 804, 1205, 1606, 2005, 2404, 2801, 3196, 3590, 3981, 4370, 4756, 5139, 5519, 5896, 6270, 6639, 7005, 7366, 7723, 8075, 8423, 8765, 9102, 9433, 9759, 10079, 10393, 10701, 11002, 11297, 11585, 11865, 12139, 12405, 12664, 12915, 13159, 13394, 13622, 13841, 14052, 14255, 14449, 14634, 14810, 14977, 15136, 15285, 15425, 15556, 15678, 15790, 15892, 15985, 16068, 16142, 16206, 16260, 16304, 16339, 16363, 16378, 16383, 16378, 16363, 16339, 16304, 16260, 16206, 16142, 16068, 15985, 15892, 15790, 15678, 15556, 15425, 15285, 15136, 14977, 14810, 14634, 14449, 14255, 14052, 13841, 13622, 13394, 13159, 12915, 12664, 12405, 12139, 11865, 11585, 11297, 11002, 10701, 10393, 10079, 9759, 9433, 9102, 8765, 8423, 8075, 7723, 7366, 7005, 6639, 6270, 5896, 5519, 5139, 4756, 4370, 3981, 3590, 3196, 2801, 2404, 2005, 1606, 1205, 804, 402, 0, -402, -804, -1205, -1606, -2005, -2404, -2801, -3196, -3590, -3981, -4370, -4756, -5139, -5519, -5896, -6270, -6639, -7005, -7366, -7723, -8075, -8423, -8765, -9102, -9433, -9759, -10079, -10393, -10701, -11002, -11297, -11585, -11865, -12139, -12405, -12664, -12915, -13159, -13394, -13622, -13841, -14052, -14255, -14449, -14634, -14810, -14977, -15136, -15285, -15425, -15556, -15678, -15790, -15892, -15985, -16068, -16142, -16206, -16260, -16304, -16339, -16363, -16378, -16383, -16378, -16363, -16339, -16304, -16260, -16206, -16142, -16068, -15985, -15892, -15790, -15678, -15556, -15425, -15285, -15136, -14977, -14810, -14634, -14449, -14255, -14052, -13841, -13622, -13394, -13159, -12915, -12664, -12405, -12139, -11865, -11585, -11297, -11002, -10701, -10393, -10079, -9759, -9433, -9102, -8765, -8423, -8075, -7723, -7366, -7005, -6639, -6270, -5896, -5519, -5139, -4756, -4370, -3981, -3590, -3196, -2801, -2404, -2005, -1606, -1205, -804, -402};

static char *digits(char *p, uint32_t v, uint32_t n)
{
    for (uint32_t i = n; i > 0; i--) {
        p[i - 1] = (char)('0' + v % 10u);
        v /= 10u;
    }
    return p + n;
}

/* degrees and hundredths of a minute, cut (not rounded: blanked digits must not round up) */
static void dm(int32_t v, uint32_t *deg, uint32_t *hm)
{
    uint32_t a = (uint32_t)(v < 0 ? -v : v);
    *deg = a / 10000000u;
    *hm = (a % 10000000u) * 3u / 5000u;                  /* 1/6000 degree = 5000/3 units */
}

/* the last `amb` of the four minute digits (mm.hh) as spaces: positions 2, 3, 5, 6 of "DDmm.hh" */
static void blank(char *p, uint32_t lead, uint32_t amb)
{
    static const uint8_t at[4] = {6, 5, 3, 2};
    for (uint32_t i = 0; i < amb && i < 4u; i++)
        p[at[i] + lead] = ' ';
}

uint32_t aprs_tx_position_text(int32_t lat_e7, int32_t lon_e7, const struct aprs_tx_station *s, char *out, uint32_t max)
{
    char b[80], *p = b;
    uint32_t d, h;
    *p++ = '!';
    dm(lat_e7, &d, &h);
    char *la = p;
    p = digits(p, d, 2);
    p = digits(p, h / 100u, 2);
    *p++ = '.';
    p = digits(p, h % 100u, 2);
    *p++ = lat_e7 < 0 ? 'S' : 'N';
    blank(la, 0, s->ambiguity);
    *p++ = s->sym_table ? s->sym_table : '/';
    dm(lon_e7, &d, &h);
    char *lo = p;
    p = digits(p, d, 3);
    p = digits(p, h / 100u, 2);
    *p++ = '.';
    p = digits(p, h % 100u, 2);
    *p++ = lon_e7 < 0 ? 'W' : 'E';
    blank(lo, 1, s->ambiguity);
    *p++ = s->sym_code ? s->sym_code : '>';
    for (const char *c = s->comment ? s->comment : ""; *c && p < b + 20 + 43; c++)
        *p++ = (*c >= 0x20 && *c <= 0x7E && *c != '|' && *c != '~') ? *c : ' ';
    uint32_t n = (uint32_t)(p - b);
    if (n > max)
        n = max;
    for (uint32_t i = 0; i < n; i++)
        out[i] = b[i];
    return n;
}

/* "JA1ABC-7" -> 7 address octets; 0 = not valid */
static int addr(const char *s, uint32_t len, int last, uint8_t *o)
{
    uint32_t i = 0, ssid = 0, n = 0;
    while (i < len && s[i] != '-') {
        char c = s[i];
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 32);
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) || n >= 6u)
            return 0;
        o[n++] = (uint8_t)(c << 1);
        i++;
    }
    if (!n)
        return 0;
    if (i < len) {                          /* "-ssid" */
        i++;
        if (i >= len || len - i > 2u)
            return 0;
        for (; i < len; i++) {
            if (s[i] < '0' || s[i] > '9')
                return 0;
            ssid = ssid * 10u + (uint32_t)(s[i] - '0');
        }
        if (ssid > 15u)
            return 0;
    }
    while (n < 6u)
        o[n++] = ' ' << 1;
    o[6] = (uint8_t)(0x60u | ssid << 1 | (last ? 1u : 0u));
    return 1;
}

static uint32_t len_of(const char *s)
{
    uint32_t n = 0;
    while (s && s[n])
        n++;
    return n;
}

int aprs_tx_call_ok(const char *call)
{
    uint8_t o[7];
    const uint32_t n = len_of(call);
    if (!addr(call, n, 1, o))
        return 0;
    int digit = 0;
    for (uint32_t i = 0; i < n && call[i] != '-'; i++)
        digit |= call[i] >= '0' && call[i] <= '9';
    static const char *const fake[] = {"N0CALL", "NOCALL", "MYCALL", "CALL", "TEST", "XX0XXX"};
    for (uint32_t k = 0; k < sizeof fake / sizeof fake[0]; k++) {
        uint32_t i = 0;
        while (fake[k][i] && (call[i] == fake[k][i] || call[i] == fake[k][i] + 32))
            i++;
        if (!fake[k][i] && (call[i] == 0 || call[i] == '-'))
            return 0;
    }
    return digit;
}

uint32_t aprs_tx_frame(const struct aprs_tx_station *s, const char *info, uint32_t info_n, uint8_t *out, uint32_t max)
{
    static const char dest[] = "APZ705";
    const char *path = s->path ? s->path : "";
    uint32_t digis = 0, pn = len_of(path);
    for (uint32_t i = 0; i < pn; i++)
        digis += path[i] == ',';
    if (pn)
        digis++;
    if (digis > 8u || 14u + 7u * digis + 2u + info_n > max)
        return 0;
    uint32_t at = 0;
    if (!addr(dest, 6, 0, out) || !aprs_tx_call_ok(s->call) || !addr(s->call, len_of(s->call), digis == 0, out + 7))
        return 0;
    at = 14;
    for (uint32_t i = 0, k = 0; k < digis; k++) {
        uint32_t j = i;
        while (j < pn && path[j] != ',')
            j++;
        if (!addr(path + i, j - i, k + 1u == digis, out + at))
            return 0;
        at += 7;
        i = j + 1;
    }
    out[at++] = 0x03;
    out[at++] = 0xF0;
    for (uint32_t i = 0; i < info_n; i++)
        out[at++] = (uint8_t)info[i];
    return at;
}

/* ---- the sound ---- */
#define STEP(f) ((uint32_t)(((uint64_t)(f) << 32) / APRS_TX_RATE))

void aprs_mod_start(struct aprs_mod *m, const uint8_t *frame, uint32_t n, uint32_t pre_ms, int32_t amp, int32_t space_db10)
{
    uint8_t *p = (uint8_t *)m;
    for (uint32_t i = 0; i < sizeof *m; i++)
        p[i] = 0;
    if (n > APRS_TX_MAX)
        n = APRS_TX_MAX;
    for (uint32_t i = 0; i < n; i++)
        m->f[i] = frame[i];
    const uint16_t fcs = aprs_fcs(frame, n);
    m->f[n] = (uint8_t)fcs;
    m->f[n + 1] = (uint8_t)(fcs >> 8);
    m->n = n + 2u;
    m->pre = (pre_ms * 1200u / 1000u + 7u) / 8u;          /* flags (8 bits each) */
    if (m->pre < 2u)
        m->pre = 2u;
    m->post = 2u;
    m->tone = 1;
    m->amp_mark = amp;
    /* 10^(db/20) in steps of 0.1 dB from a small table of whole dB and an interpolation */
    static const uint16_t db[13] = {16384, 18383, 20626, 23143, 25967, 29135, 32690, 36679, 41155, 46177, 51811,
                                    58133, 65227};       /* 2^14 * 10^(k/20), k = 0..12 */
    int32_t d = space_db10 < -60 ? -60 : space_db10 > 60 ? 60 : space_db10, mag = d < 0 ? -d : d;
    uint32_t k = (uint32_t)mag / 10u, f = (uint32_t)mag % 10u;
    uint32_t g = db[k] + (k < 12u ? (uint32_t)(db[k + 1] - db[k]) * f / 10u : 0u);   /* Q14 */
    int32_t s = d >= 0 ? (int32_t)((int64_t)amp * g >> 14) : (int32_t)(((int64_t)amp << 14) / g);
    m->amp_space = s > 32767 ? 32767 : s;
}

/* the next bit to send, or -1 at the end */
static int next_bit(struct aprs_mod *m)
{
    for (;;) {
        if (m->part == 0 || m->part == 2) {
            const uint32_t flags = m->part == 0 ? m->pre : m->post;
            if (m->at < flags * 8u) {
                const uint32_t b = (0x7Eu >> (m->at % 8u)) & 1u;
                m->at++;
                return (int)b;
            }
            m->part++;
            m->at = 0;
            m->ones = 0;
            continue;
        }
        if (m->part == 1) {
            if (m->stuff) {
                m->stuff = 0;
                m->ones = 0;
                return 0;
            }
            if (m->at < m->n * 8u) {
                const uint32_t b = (m->f[m->at / 8u] >> (m->at % 8u)) & 1u;
                m->at++;
                if (b) {
                    if (++m->ones == 5u)
                        m->stuff = 1;
                } else {
                    m->ones = 0;
                }
                return (int)b;
            }
            m->part = 2;
            m->at = 0;
            continue;
        }
        return -1;
    }
}

uint32_t aprs_mod_samples(struct aprs_mod *m, int16_t *out, uint32_t count)
{
    uint32_t made = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (m->part == 3) {
            out[i] = 0;
            continue;
        }
        if (m->clk < 1200u) {                /* the start of a bit: NRZI, a 0 changes the tone */
            const int b = next_bit(m);
            if (b < 0) {
                m->part = 3;
                out[i] = 0;
                continue;
            }
            if (!b)
                m->tone ^= 1u;
        }
        m->clk += 1200u;
        if (m->clk >= APRS_TX_RATE)
            m->clk -= APRS_TX_RATE;
        m->phase += m->tone ? STEP(1200) : STEP(2200);
        const int32_t a = m->tone ? m->amp_mark : m->amp_space;
        out[i] = (int16_t)((int32_t)sine[m->phase >> 24] * a >> 14);
        made++;
        m->samples++;
    }
    return made;
}

uint32_t aprs_mod_length(const struct aprs_mod *m)
{
    /* bits: flags, the frame with its zeros (an upper bound: one zero every 5 bits), then samples */
    const uint32_t bits = (m->pre + m->post) * 8u + m->n * 8u + m->n * 8u / 5u;
    return (bits * APRS_TX_RATE + 1199u) / 1200u;
}
