/* SPDX-License-Identifier: MIT */
/* AX.25 UI frames and their text line: see aprs_ax25.h. */
#include "aprs_ax25.h"

int aprs_ax25_parse(const uint8_t *b, uint32_t n, struct aprs_ax25 *x)
{
    uint32_t p = 0, na = 0;
    for (;;) {
        if (na >= APRS_MAX_ADDR || p + 7 > n)
            return -1;
        struct aprs_addr *a = &x->a[na];
        uint32_t len = 0;
        for (uint32_t i = 0; i < 6; i++) {
            uint8_t c = b[p + i];
            if (c & 1)                       /* the extension bit only in the SSID octet */
                return -1;
            c >>= 1;
            if (c < 0x20 || c > 0x7E)
                return -1;
            if (na == 0)
                x->dest6[i] = (char)c;
            if (c != ' ')
                len = i + 1;
            a->call[i] = (char)c;
        }
        if (len == 0)
            return -1;
        a->call[len] = 0;
        uint8_t s = b[p + 6];
        a->ssid = (s >> 1) & 15;
        a->h = (s >> 7) & 1;
        p += 7;
        na++;
        if (s & 1)
            break;
    }
    if (na < 2)
        return -1;
    x->dest6[6] = 0;
    x->naddr = (uint8_t)na;
    if (p + 2 > n)
        return -1;
    if ((b[p] & 0xEF) != 0x03 || b[p + 1] != 0xF0)  /* UI (P/F bit either way), no layer 3 */
        return -2;
    x->info = b + p + 2;
    x->info_len = (uint16_t)(n - p - 2);
    return 0;
}

uint32_t aprs_call_text(const struct aprs_addr *a, char *out)
{
    uint32_t n = 0;
    for (const char *s = a->call; *s; s++)
        out[n++] = *s;
    if (a->ssid) {
        out[n++] = '-';
        if (a->ssid >= 10)
            out[n++] = '1';
        out[n++] = (char)('0' + a->ssid % 10);
    }
    out[n] = 0;
    return n;
}

static uint32_t put(char *out, uint32_t n, uint32_t size, char c)
{
    if (n + 1 < size)
        out[n++] = c;
    return n;
}

static uint32_t puts_(char *out, uint32_t n, uint32_t size, const char *s)
{
    while (*s)
        n = put(out, n, size, *s++);
    return n;
}

uint32_t aprs_tnc2(const struct aprs_ax25 *x, char *out, uint32_t size)
{
    char c[10];
    uint32_t n = 0;
    if (size == 0)
        return 0;
    aprs_call_text(&x->a[1], c);
    n = puts_(out, n, size, c);
    n = put(out, n, size, '>');
    aprs_call_text(&x->a[0], c);
    n = puts_(out, n, size, c);
    int last_h = -1;
    for (int i = 2; i < x->naddr; i++)
        if (x->a[i].h)
            last_h = i;
    for (int i = 2; i < x->naddr; i++) {
        n = put(out, n, size, ',');
        aprs_call_text(&x->a[i], c);
        n = puts_(out, n, size, c);
        if (i == last_h)
            n = put(out, n, size, '*');
    }
    n = put(out, n, size, ':');
    for (uint32_t i = 0; i < x->info_len; i++) {
        uint8_t v = x->info[i];
        if (v == 0x0D)
            n = puts_(out, n, size, "<0x0d>");
        else if (v == 0x0A)
            n = puts_(out, n, size, "<0x0a>");
        else
            n = put(out, n, size, (char)v);
    }
    out[n] = 0;
    return n;
}
