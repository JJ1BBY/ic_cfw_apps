/* SPDX-License-Identifier: MIT */
/* The APRS information field: see aprs_parse.h. Chapter numbers are those of
 * APRS Protocol Reference 1.0.1. */
#include "aprs_parse.h"

uint32_t aprs_pow(uint32_t base_q30, uint32_t n, uint32_t mul)
{
    /* a number as m * 2^(e - 30) with m in [2^30, 2^31): repeated squaring */
    uint64_t m = 1u << 30, b = base_q30;
    int32_t e = 0, be = 0;
    while (n) {
        if (n & 1) {
            m = (m * b) >> 30;
            e += be;
            if (m >= (2ull << 30)) { m >>= 1; e++; }
        }
        n >>= 1;
        if (!n)
            break;
        b = (b * b) >> 30;
        be *= 2;
        if (b >= (2ull << 30)) { b >>= 1; be++; }
        if (be > 40)
            return 0x7FFFFFFF;
    }
    if (e > 40)
        return 0x7FFFFFFF;
    uint64_t r = m * mul;                    /* < 2^31 * 2^32 */
    int32_t sh = 30 - e;
    if (sh > 0)
        r = (r + (1ull << (sh - 1))) >> sh;
    else {
        if (r >> (63 + sh))
            return 0x7FFFFFFF;
        r <<= -sh;
    }
    return r > 0x7FFFFFFF ? 0x7FFFFFFF : (uint32_t)r;
}

static int dig(uint8_t c)
{
    return c >= '0' && c <= '9' ? c - '0' : -1;
}

/* n digits at p (spaces allowed if sp: counted in *blank, taken as 0); -1 if not */
static int32_t num(const uint8_t *p, uint32_t n, int sp, uint32_t *blank)
{
    int32_t v = 0;
    for (uint32_t i = 0; i < n; i++) {
        int d = dig(p[i]);
        if (d < 0) {
            if (!(sp && p[i] == ' '))
                return -1;
            d = 0;
            if (blank)
                (*blank)++;
        }
        v = v * 10 + d;
    }
    return v;
}

/* half the box an ambiguity leaves, in hundredths of a minute (ch. 6) */
static const int32_t amb_half[5] = {0, 5, 50, 500, 3000};

/* hundredths of a minute -> 1e-7 degrees */
static int32_t hm_e7(int32_t hm)
{
    return (hm * 5000 + 1) / 3;
}

/* "ddmm.hhN/dddmm.hhW$" (ch. 6): 19 bytes at p. 0 = ok */
static int pos_plain(const uint8_t *p, uint32_t n, struct aprs_info *o)
{
    if (n < 19 || p[4] != '.' || p[14] != '.')
        return -1;
    uint32_t blank = 0;
    int32_t dd = num(p, 2, 0, 0), mm = num(p + 2, 2, 1, &blank), hh = num(p + 5, 2, 1, &blank);
    if (dd < 0 || mm < 0 || hh < 0 || dd > 90 || mm > 59 || (p[7] != 'N' && p[7] != 'S'))
        return -1;
    /* blanks must be the last digits: "4903.5 ", "4903.  ", "490 .  ", "49  .  " */
    static const uint8_t at[4] = {6, 5, 3, 2};
    for (uint32_t i = 0; i < blank; i++)
        if (p[at[i]] != ' ')
            return -1;
    int32_t ddd = num(p + 9, 3, 0, 0);
    uint32_t lb = 0;
    int32_t lm = num(p + 12, 2, 1, &lb), lh = num(p + 15, 2, 1, &lb);
    if (ddd < 0 || lm < 0 || lh < 0 || ddd > 180 || lm > 59 || (p[17] != 'E' && p[17] != 'W'))
        return -1;
    /* the latitude's ambiguity applies to the longitude as well: drop those digits */
    static const int32_t cut[5] = {1, 10, 100, 1000, 6000};
    int32_t lat_hm = mm * 100 + hh, lon_hm = lm * 100 + lh;
    if (blank) {
        lat_hm = lat_hm / cut[blank] * cut[blank] + amb_half[blank];
        lon_hm = lon_hm / cut[blank] * cut[blank] + amb_half[blank];
    }
    int32_t lat = dd * 10000000 + hm_e7(lat_hm), lon = ddd * 10000000 + hm_e7(lon_hm);
    o->lat_e7 = p[7] == 'S' ? -lat : lat;
    o->lon_e7 = p[17] == 'W' ? -lon : lon;
    o->sym_table = (char)p[8];
    o->sym_code = (char)p[18];
    o->ambiguity = (uint8_t)blank;
    o->has_pos = 1;
    return 0;
}

static int b91(uint8_t c)
{
    return c >= 33 && c <= 123 ? c - 33 : -1;
}

/* "/YYYYXXXX$csT" (ch. 9): 13 bytes at p. 0 = ok */
static int pos_comp(const uint8_t *p, uint32_t n, struct aprs_info *o)
{
    if (n < 13)
        return -1;
    uint8_t t = p[0];
    if (!(t == '/' || t == '\\' || (t >= 'A' && t <= 'Z') || (t >= 'a' && t <= 'j')))
        return -1;
    uint32_t y = 0, x = 0;
    for (int i = 0; i < 4; i++) {
        int a = b91(p[1 + i]), b = b91(p[5 + i]);
        if (a < 0 || b < 0)
            return -1;
        y = y * 91 + (uint32_t)a;
        x = x * 91 + (uint32_t)b;
    }
    /* lat = 90 - y / 380926, lon = -180 + x / 190463 (degrees); 1e7 / 380926 and
     * 1e7 / 190463 as multipliers with 24 fraction bits: round(1e7 / 380926 * 2^24),
     * round(1e7 / 190463 * 2^24) */
    uint32_t ly = (uint32_t)(((uint64_t)y * 440432420u + (1u << 23)) >> 24);
    uint32_t lx = (uint32_t)(((uint64_t)x * 880864840u + (1u << 23)) >> 24);
    if (ly > 1800000000u || lx > 3600000000u)
        return -1;
    o->lat_e7 = 900000000 - (int32_t)ly;
    o->lon_e7 = (int32_t)(lx - 1800000000u);
    o->sym_table = (char)t;
    o->sym_code = (char)p[9];
    o->compressed = 1;
    o->has_pos = 1;
    uint8_t c = p[10], s = p[11], ty = p[12];
    if (c == ' ')
        return 0;
    int cv = b91(c), sv = b91(s), tv = b91(ty);
    if (cv < 0 || sv < 0)
        return 0;
    if (tv >= 0 && ((tv >> 3) & 3) == 2) {              /* from a GGA sentence: altitude */
        uint32_t ft = aprs_pow(APRS_Q30_1_002, (uint32_t)(cv * 91 + sv), 3048);
        o->alt_m = (int32_t)((ft + 5000) / 10000);
    } else if (c == '{') {                              /* radio range: 2 * 1.08^s miles */
        o->range_km = (int32_t)((aprs_pow(APRS_Q30_1_08, (uint32_t)sv, 3218) + 500) / 1000);
    } else if (cv <= 89) {
        int32_t course = cv * 4;
        o->course = (int16_t)(course ? course : APRS_UNKNOWN);
        o->speed_kn = (int16_t)(aprs_pow(APRS_Q30_1_08, (uint32_t)sv, 1) - 1);
    }
    return 0;
}

/* a position at p, plain if it starts with a digit, else compressed; the bytes used or -1 */
static int32_t position(const uint8_t *p, uint32_t n, struct aprs_info *o)
{
    if (n && dig(p[0]) >= 0)
        return pos_plain(p, n, o) ? -1 : 19;
    return pos_comp(p, n, o) ? -1 : 13;
}

/* DHM "092345z" "092345/", HMS "234517h" (ch. 6); mdhm: 8 digits. 0 = ok */
static int timestamp(const uint8_t *p, uint32_t n, int mdhm, struct aprs_info *o)
{
    uint32_t len = mdhm ? 8 : 7;
    if (n < len || num(p, mdhm ? 8 : 6, 0, 0) < 0)
        return -1;
    if (!mdhm && p[6] != 'z' && p[6] != '/' && p[6] != 'h')
        return -1;
    for (uint32_t i = 0; i < len; i++)
        o->time[i] = (char)p[i];
    o->time[len] = 0;
    return 0;
}

/* a field of `width` digits (a leading '-' allowed), or dots / spaces = not sent */
static int wx_value(const uint8_t *p, uint32_t width, int16_t *out)
{
    int32_t v = 0, neg = 0, unknown = 0;
    for (uint32_t i = 0; i < width; i++) {
        uint8_t c = p[i];
        if (c == '.' || c == ' ')
            unknown = 1;
        else if (c == '-' && i == 0)
            neg = 1;
        else if (dig(c) >= 0)
            v = v * 10 + dig(c);
        else
            return -1;
    }
    *out = (int16_t)(unknown ? APRS_UNKNOWN : neg ? -v : v);
    return 0;
}

/* weather fields "g005t077r000p000P000h50b09900" (ch. 12); the bytes used */
static uint32_t wx_fields(const uint8_t *p, uint32_t n, struct aprs_info *o)
{
    uint32_t i = 0;
    while (i < n) {
        uint8_t c = p[i];
        uint32_t w = c == 'h' ? 2 : c == 'b' ? 5 : 3;
        int16_t v, dummy;
        int16_t *dst = c == 'c' ? &o->wx_dir : c == 's' ? &o->wx_wind : c == 'g' ? &o->wx_gust
                     : c == 't' ? &o->wx_temp : c == 'r' ? &o->wx_rain1h : c == 'h' ? &o->wx_hum : &dummy;
        if (!(c == 'c' || c == 's' || c == 'g' || c == 't' || c == 'r' || c == 'p' || c == 'P' || c == 'h'
              || c == 'b' || c == 'L' || c == 'l' || c == '#'))
            break;
        if (i + 1 + w > n)
            break;
        if (c == 'b') {
            int32_t b = 0, unknown = 0;
            for (uint32_t k = 0; k < 5; k++) {
                int d = dig(p[i + 1 + k]);
                if (d < 0) {
                    if (p[i + 1 + k] != '.' && p[i + 1 + k] != ' ')
                        return i;
                    unknown = 1;
                    d = 0;
                }
                b = b * 10 + d;
            }
            o->wx_press = unknown ? APRS_UNKNOWN : b;
        } else {
            if (wx_value(p + i + 1, w, &v))
                break;
            if (c == 'h' && v == 0)
                v = 100;                                /* "00 = 100%" */
            *dst = v;
        }
        o->has_wx = 1;
        i += 1 + w;
    }
    return i;
}

/* after a plain position's symbol: the 7-byte data extension (ch. 7) and, for
 * the weather symbol, the weather fields; the bytes used */
static uint32_t extension(const uint8_t *p, uint32_t n, struct aprs_info *o)
{
    if (n < 7)
        return 0;
    if (p[3] == '/') {
        int16_t a, b;
        if (wx_value(p, 3, &a) || wx_value(p + 4, 3, &b))
            return 0;
        if (o->sym_code == '_') {
            o->wx_dir = a;
            o->wx_wind = b;
            o->has_wx = 1;
            return 7 + wx_fields(p + 7, n - 7, o);
        }
        o->course = (int16_t)(a == 0 ? APRS_UNKNOWN : a);
        o->speed_kn = b;
        return 7;
    }
    if (p[0] == 'R' && p[1] == 'N' && p[2] == 'G') {
        int32_t mi = num(p + 3, 4, 0, 0);
        if (mi < 0)
            return 0;
        o->range_km = (mi * 1609 + 500) / 1000;
        return 7;
    }
    if ((p[0] == 'P' && p[1] == 'H' && p[2] == 'G') || (p[0] == 'D' && p[1] == 'F' && p[2] == 'S'))
        return 7;
    if (o->sym_code == '_')
        return wx_fields(p, n, o);
    return 0;
}

/* the text from p to the end: "/A=001234" in it, and the bytes that are not printable ASCII */
static void text(const uint8_t *info, uint32_t at, uint32_t n, struct aprs_info *o)
{
    if (at > n)
        at = n;
    o->text_at = (uint16_t)at;
    o->text_len = (uint16_t)(n - at);
    for (uint32_t i = at; i < n; i++) {
        if (info[i] < 0x20 || info[i] > 0x7E)
            o->non_ascii++;
        if (o->alt_m == APRS_NO_ALT && i + 9 <= n && info[i] == '/' && info[i + 1] == 'A' && info[i + 2] == '=') {
            int32_t ft = info[i + 3] == '-' ? -num(info + i + 4, 5, 0, 0) : num(info + i + 3, 6, 0, 0);
            if (ft != -1 && !(info[i + 3] == '-' && ft == 1))
                o->alt_m = (ft * 3048 + (ft < 0 ? -5000 : 5000)) / 10000;
        }
    }
}

/* ---- Mic-E (ch. 10) ---- */
/* a destination character: its digit (10 = blank), and its message bit kind
 * (0 = 0, 1 = standard 1, 2 = custom 1); -1 = not a Mic-E character */
static int mice_char(char c, int *bit)
{
    if (c >= '0' && c <= '9') { *bit = 0; return c - '0'; }
    if (c >= 'A' && c <= 'J') { *bit = 2; return c - 'A'; }
    if (c == 'K') { *bit = 2; return 10; }
    if (c == 'L') { *bit = 0; return 10; }
    if (c >= 'P' && c <= 'Y') { *bit = 1; return c - 'P'; }
    if (c == 'Z') { *bit = 1; return 10; }
    return -1;
}

static int mice(const char *dest6, const uint8_t *info, uint32_t n, struct aprs_info *o)
{
    if (n < 9)
        return -1;
    int d[6], bit[6];
    for (int i = 0; i < 6; i++) {
        d[i] = mice_char(dest6[i], &bit[i]);
        if (d[i] < 0)
            return -1;
    }
    if (bit[3] == 2 || bit[4] == 2 || bit[5] == 2)      /* A..K are not used in bytes 4..6 */
        return -1;
    /* blanks must be the last digits */
    uint32_t blank = 0;
    for (int i = 5; i >= 0 && d[i] == 10; i--)
        blank++;
    for (int i = 0; i < 6 - (int)blank; i++)
        if (d[i] == 10)
            return -1;
    if (blank > 4)
        return -1;
    for (int i = 6 - (int)blank; i < 6; i++)
        d[i] = 0;
    int32_t dd = d[0] * 10 + d[1], mm = d[2] * 10 + d[3], hh = d[4] * 10 + d[5];
    if (dd > 90 || mm > 59)
        return -1;
    int north = bit[3] == 1, off100 = bit[4] == 1, west = bit[5] == 1;
    int32_t ld = info[1] - 28, lm = info[2] - 28, lh = info[3] - 28;
    if (off100)
        ld += 100;
    if (ld >= 180 && ld <= 189)
        ld -= 80;
    else if (ld >= 190 && ld <= 199)
        ld -= 190;
    if (lm >= 60)
        lm -= 60;
    if (ld < 0 || ld > 179 || lm < 0 || lm > 59 || lh < 0 || lh > 99)
        return -1;
    static const int32_t cut[5] = {1, 10, 100, 1000, 6000};
    int32_t lat_hm = mm * 100 + hh, lon_hm = lm * 100 + lh;
    if (blank) {
        lat_hm = lat_hm / cut[blank] * cut[blank] + amb_half[blank];
        lon_hm = lon_hm / cut[blank] * cut[blank] + amb_half[blank];
    }
    int32_t lat = dd * 10000000 + hm_e7(lat_hm), lon = ld * 10000000 + hm_e7(lon_hm);
    o->lat_e7 = north ? lat : -lat;
    o->lon_e7 = west ? -lon : lon;
    o->ambiguity = (uint8_t)blank;
    o->has_pos = 1;
    int32_t sp = info[4] - 28, dc = info[5] - 28, se = info[6] - 28;
    if (sp >= 0 && dc >= 0 && se >= 0) {
        int32_t speed = sp * 10 + dc / 10, course = (dc % 10) * 100 + se;
        if (speed >= 800)
            speed -= 800;
        if (course >= 400)
            course -= 400;
        o->speed_kn = (int16_t)speed;
        o->course = (int16_t)(course > 0 && course <= 360 ? course : APRS_UNKNOWN);
    }
    o->sym_code = (char)info[7];
    o->sym_table = (char)info[8];
    /* the message: bits A, B, C */
    int std = 0, cus = 0, v = 0;
    for (int i = 0; i < 3; i++) {
        v = v * 2 + (bit[i] != 0);
        std += bit[i] == 1;
        cus += bit[i] == 2;
    }
    o->mice_msg = (uint8_t)(v == 0 ? 7 : std && cus ? 15 : (cus ? 8 : 0) + 7 - v);
    o->kind = APRS_K_MICE;
    /* telemetry, or the status text (a Kenwood type code first, then maybe "xxx}") */
    uint32_t at = 9;
    if (at < n && (info[at] == '`' || info[at] == '\'' || info[at] == 0x1D)) {
        text(info, n, n, o);
        return 0;
    }
    if (at < n && (info[at] == '>' || info[at] == ']'))
        at++;
    if (at + 4 <= n && info[at + 3] == '}') {
        int a = b91(info[at]), b = b91(info[at + 1]), c = b91(info[at + 2]);
        if (a >= 0 && b >= 0 && c >= 0) {
            o->alt_m = a * 8281 + b * 91 + c - 10000;
            at += 4;
        }
    }
    text(info, at, n, o);
    return 0;
}

static void clear(struct aprs_info *o)
{
    uint8_t *p = (uint8_t *)o;
    for (uint32_t i = 0; i < sizeof *o; i++)
        p[i] = 0;
    o->course = o->speed_kn = APRS_UNKNOWN;
    o->wx_dir = o->wx_wind = o->wx_gust = o->wx_temp = o->wx_rain1h = o->wx_hum = APRS_UNKNOWN;
    o->wx_press = APRS_UNKNOWN;
    o->alt_m = APRS_NO_ALT;
}

static void name_of(const uint8_t *p, uint32_t len, char *out)
{
    uint32_t end = 0;
    for (uint32_t i = 0; i < len; i++) {
        out[i] = (char)p[i];
        if (p[i] != ' ')
            end = i + 1;
    }
    out[end] = 0;
}

/* a position report body at `at`: the position, extension, text. 0 = ok */
static int report(const uint8_t *info, uint32_t at, uint32_t n, struct aprs_info *o)
{
    int32_t used = position(info + at, n - at, o);
    if (used < 0)
        return -1;
    at += (uint32_t)used;
    if (!o->compressed) {
        at += extension(info + at, n - at, o);
    } else if (o->sym_code == '_') {
        /* compressed weather (ch. 12): cs is the wind, then the weather fields */
        o->wx_dir = o->course;
        o->wx_wind = o->speed_kn;
        o->course = o->speed_kn = APRS_UNKNOWN;
        o->has_wx = 1;
        at += wx_fields(info + at, n - at, o);
    }
    text(info, at, n, o);
    return 0;
}

int aprs_parse(const char *dest6, const uint8_t *info, uint32_t n, struct aprs_info *o)
{
    clear(o);
    if (n == 0) {
        o->kind = APRS_K_OTHER;
        return o->kind;
    }
    uint8_t t = info[0];
    o->dti = t;
    int ok = -1;
    switch (t) {
    case '!': case '=':
        o->messaging = t == '=';
        ok = report(info, 1, n, o);
        if (!ok)
            o->kind = APRS_K_POS;
        break;
    case '/': case '@':
        o->messaging = t == '@';
        if (!timestamp(info + 1, n - 1, 0, o))
            ok = report(info, 8, n, o);
        if (!ok)
            o->kind = APRS_K_POS;
        break;
    case '`': case '\'': case 0x1C: case 0x1D:
        ok = mice(dest6, info, n, o);
        break;
    case ';':
        /* "An Object always has a timestamp" (ch. 11), but the example in ch. 12
         * (;BRENDA) has none: take it without one too */
        if (n >= 12 && (info[10] == '*' || info[10] == '_')) {
            name_of(info + 1, 9, o->name);
            o->killed = info[10] == '_';
            if (!timestamp(info + 11, n - 11, 0, o))
                ok = report(info, 18, n, o);
            else
                ok = report(info, 11, n, o);
            if (!ok)
                o->kind = APRS_K_OBJECT;
        }
        break;
    case ')':
        for (uint32_t i = 4; i <= 10 && i < n; i++)
            if (info[i] == '!' || info[i] == '_') {
                name_of(info + 1, i - 1, o->name);
                o->killed = info[i] == '_';
                ok = report(info, i + 1, n, o);
                if (!ok)
                    o->kind = APRS_K_ITEM;
                break;
            }
        break;
    case ':':
        if (n >= 11 && info[10] == ':') {
            name_of(info + 1, 9, o->name);
            uint32_t at = 11, end = n;
            if (n >= 14 && (info[11] == 'a' || info[11] == 'r') &&
                ((info[12] == 'c' && info[13] == 'k') || (info[12] == 'e' && info[13] == 'j'))) {
                o->msg_ack = info[11] == 'a' ? 1 : 2;
                at = 14;
                uint32_t k = 0;
                while (at + k < n && k < 5) {
                    o->msg_id[k] = (char)info[at + k];
                    k++;
                }
                o->msg_id[k] = 0;
                at = n;
            } else {
                for (uint32_t i = 11; i < n; i++)
                    if (info[i] == '{') {
                        uint32_t k = 0;
                        while (i + 1 + k < n && k < 5 && info[i + 1 + k] != '}') {
                            o->msg_id[k] = (char)info[i + 1 + k];
                            k++;
                        }
                        o->msg_id[k] = 0;
                        end = i;
                        break;
                    }
            }
            text(info, at, end, o);
            o->kind = APRS_K_MESSAGE;
            ok = 0;
        }
        break;
    case '>': {
        uint32_t at = 1;
        if (!timestamp(info + 1, n - 1, 0, o) && info[7] == 'z') {
            at = 8;
        } else {
            o->time[0] = 0;
            /* a locator "IO91SX/-" or "IO91/G": letters A..R, digits, then table and code */
            uint32_t g = 0;
            if (n >= 7 && info[1] >= 'A' && info[1] <= 'R' && info[2] >= 'A' && info[2] <= 'R'
                && dig(info[3]) >= 0 && dig(info[4]) >= 0) {
                g = 4;
                if (n >= 9 && ((info[5] | 0x20) >= 'a' && (info[5] | 0x20) <= 'x')
                    && ((info[6] | 0x20) >= 'a' && (info[6] | 0x20) <= 'x') && (n == 9 || info[9] == ' '))
                    g = 6;
                if (1 + g + 2 <= n && (n == 1 + g + 2 || info[1 + g + 2] == ' ')) {
                    for (uint32_t i = 0; i < g; i++)
                        o->grid[i] = (char)info[1 + i];
                    o->grid[g] = 0;
                    o->sym_table = (char)info[1 + g];
                    o->sym_code = (char)info[2 + g];
                    at = 1 + g + 2;
                    if (at < n)
                        at++;                                   /* the space before the text */
                }
            }
        }
        text(info, at, n, o);
        o->kind = APRS_K_STATUS;
        ok = 0;
        break;
    }
    case '_':
        if (!timestamp(info + 1, n - 1, 1, o)) {
            uint32_t used = wx_fields(info + 9, n - 9, o);
            text(info, 9 + used, n, o);
            o->kind = APRS_K_WX;
            ok = 0;
        }
        break;
    default:
        break;
    }
    if (ok && t != '!') {
        /* a '!' up to the 40th character (ch. 5: TNCs with fixed text first) */
        for (uint32_t i = 1; i < n && i < 40; i++)
            if (info[i] == '!') {
                clear(o);
                o->dti = '!';
                if (!report(info, i + 1, n, o)) {
                    o->kind = APRS_K_POS;
                    ok = 0;
                }
                break;
            }
    }
    if (ok) {
        /* no struct copies here: the module has no memcpy */
        clear(o);
        o->dti = t;
        o->kind = APRS_K_OTHER;
        text(info, 0, n, o);
    }
    return o->kind;
}
