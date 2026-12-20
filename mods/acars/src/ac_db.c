/* SPDX-License-Identifier: MIT */
/* The aircraft data on the card (ac_db.h). */
#include "ac_db.h"

/* what DETAIL can show of each field (ui.c: 34 columns less the names) */
static const uint8_t width[AC_DB_FIELDS] = { 4, 20, 21, 19, 3, 16, 20, 20, 10, 10, 26, 25 };

static uint32_t u16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t u24(const uint8_t *p) { return u16(p) | (uint32_t)p[2] << 16; }
static uint32_t u32(const uint8_t *p) { return u24(p) | (uint32_t)p[3] << 24; }

int ac_db_head(const uint8_t *h, struct ac_db_file *f)
{
    if (h[0] != 'A' || h[1] != 'C' || h[2] != 'D' || h[3] != '2')
        return 0;
    f->records = u32(h + 4);
    f->types = u32(h + 8);
    f->at_records = u32(h + 12);
    f->at_types = u32(h + 16);
    f->at_small = u32(h + 20);
    f->at_big = u32(h + 24);
    return f->records != 0;
}

int ac_db_key(const char *addr, uint8_t *key)
{
    uint32_t k = 0;
    for (uint32_t i = 0; i < AC_DB_KEY; i++)
        key[i] = 0;
    for (; *addr && k < AC_DB_KEY; addr++) {
        char c = *addr;
        if (c == '.' || c == '-' || c == ' ')
            continue;
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 32);
        key[k++] = (uint8_t)c;
    }
    return k != 0;
}

int ac_db_cmp(const uint8_t *a, const uint8_t *b)
{
    for (uint32_t i = 0; i < AC_DB_KEY; i++)
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    return 0;
}

uint32_t ac_db_type_of(const uint8_t *frec)
{
    return u24(frec + 8);
}

uint32_t ac_db_where(const struct ac_db_file *f, const uint8_t *r, const uint8_t *t, uint32_t field)
{
    uint32_t big = 0, small = 0;
    switch (field) {
    case AC_DB_TYPE: small = u16(t); break;
    case AC_DB_MODEL: big = u24(t + 2); break;
    case AC_DB_MAKER: big = u24(t + 5); break;
    case AC_DB_MAKER_ICAO: small = u16(t + 8); break;
    case AC_DB_CLASS: small = u16(t + 10); break;
    case AC_DB_ENGINES: small = u16(t + 12); break;
    case AC_DB_SERIAL: big = u24(r + 11); break;
    case AC_DB_LINE: small = u16(r + 14); break;
    case AC_DB_BUILT: small = u16(r + 16); break;
    case AC_DB_FIRST_FLIGHT: small = u16(r + 18); break;
    case AC_DB_COUNTRY: small = u16(r + 20); break;
    case AC_DB_CALLSIGN: small = u16(r + 22); break;
    default: break;
    }
    if (big)
        return f->at_big + big;
    if (small)
        return f->at_small + small * 2u;
    return 0;
}

static uint32_t offset(uint32_t field)
{
    uint32_t at = AC_DB_KEY;
    for (uint32_t i = 0; i < field; i++)
        at += width[i];
    return at;
}

uint32_t ac_db_width(uint32_t field)
{
    return field < AC_DB_FIELDS ? width[field] : 0u;
}

void ac_db_put(uint8_t *rec, uint32_t field, const char *s, uint32_t n)
{
    if (field >= AC_DB_FIELDS)
        return;
    uint8_t *p = rec + offset(field);
    for (uint32_t i = 0; i < width[field]; i++) {
        const uint8_t c = i < n ? (uint8_t)s[i] : 0u;
        p[i] = c;
        if (!c)
            n = 0;                          /* the rest 0 */
    }
}

uint32_t ac_db_field(const uint8_t *rec, uint32_t f, char *out)
{
    uint32_t n = 0;
    if (f < AC_DB_FIELDS) {
        const uint8_t *p = rec + offset(f);
        while (n < width[f] && p[n]) {
            out[n] = (char)p[n];
            n++;
        }
    }
    out[n] = 0;
    return n;
}
