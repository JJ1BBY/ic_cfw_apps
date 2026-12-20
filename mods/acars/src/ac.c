/* SPDX-License-Identifier: MIT */
/* See ac.h. */
#include "ac.h"
#include "ac_geo.h"
#include "ac_pos.h"

void ac_init(struct ac_table *t)
{
    uint8_t *p = (uint8_t *)t;
    for (uint32_t i = 0; i < sizeof *t; i++)
        p[i] = 0;
}

static int same(const char *a, const char *b, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static int upper(char c)
{
    return c >= 'A' && c <= 'Z';
}

static int digit(char c)
{
    return c >= '0' && c <= '9';
}

/* FLIGHT. Not settled: the pages we could read name
 * a message number and a flight number at the start of a downlink's text but
 * not their lengths. Taken here: a text that starts with a letter, two digits
 * and a letter (the message number) and then six letters or digits has the
 * flight in those six. Anything else: no flight. Recordings will tell. */
static void flight_of(struct ac_entry *e)
{
    const char *x = e->text;
    e->flight[0] = 0;
    if (e->text_len < 10 || !upper(x[0]) || !digit(x[1]) || !digit(x[2]) || !upper(x[3]))
        return;
    for (uint32_t i = 4; i < 10; i++)
        if (!upper(x[i]) && !digit(x[i]))
            return;
    for (uint32_t i = 0; i < 6; i++)
        e->flight[i] = x[4 + i];
    e->flight[6] = 0;
}

uint32_t ac_add(struct ac_table *t, const struct acars_frame *f, const struct acars_msg *m,
                uint32_t hh, uint32_t mm, uint32_t ss, const int32_t *own, int *fresh)
{
    uint32_t pos = 0, slot;
    int is_new = 1;
    while (pos < t->n && !same(t->e[t->order[pos]].addr, m->addr, 7))
        pos++;
    if (pos < t->n) {
        slot = t->order[pos];
        is_new = 0;
    } else if (t->n < AC_MAX) {
        slot = t->n++;
        pos = t->n - 1;
    } else {
        pos = AC_MAX - 1;                   /* the one heard longest ago */
        slot = t->order[pos];
    }
    for (; pos > 0; pos--)
        t->order[pos] = t->order[pos - 1];
    t->order[0] = (uint8_t)slot;

    struct ac_entry *e = &t->e[slot];
    for (uint32_t i = 0; i < 8; i++)
        e->addr[i] = m->addr[i];
    e->label[0] = m->label[0];
    e->label[1] = m->label[1];
    e->label[2] = 0;
    e->block = m->block;
    e->hh = (uint8_t)hh;
    e->mm = (uint8_t)mm;
    e->ss = (uint8_t)ss;
    e->bad = f->parity_errors != 0;
    uint32_t n = m->text_len > AC_TEXT ? AC_TEXT : m->text_len;
    for (uint32_t i = 0; i < n; i++)
        e->text[i] = (char)(f->raw[m->text_at + i] & 0x7F);
    e->text_len = (uint16_t)n;
    flight_of(e);
    if (is_new) {
        e->has_pos = 0;
        e->flag = AC_NO_FLAG;
        e->heading = AC_NO_HEADING;
    }
    int32_t la, lo, dx, dy;
    if (ac_pos_find(e->text, n, &la, &lo)
        && (!own || (!ac_geo_vec(own[0], own[1], la, lo, &dx, &dy) && ac_geo_km(dx, dy) <= AC_REACH_KM))) {
        if (e->has_pos && !ac_geo_vec(e->lat, e->lon, la, lo, &dx, &dy)
            && (dx >= AC_MOVED || dx <= -AC_MOVED || dy >= AC_MOVED || dy <= -AC_MOVED))
            e->heading = (uint16_t)ac_geo_bearing(dx, dy);
        e->lat = la;
        e->lon = lo;
        e->has_pos = 1;
    }
    if (fresh)
        *fresh = is_new;
    t->gen++;
    return slot;
}

int ac_text_line(const struct ac_entry *e, uint32_t cols, uint32_t line, char *out)
{
    uint32_t i = 0, row = 0;
    const uint32_t n = e->text_len;
    for (;;) {
        uint32_t k = 0;
        int ended = 0;
        while (i < n && k < cols) {
            char c = e->text[i];
            if (c == '\r' || c == '\n') {
                i += (c == '\r' && i + 1 < n && e->text[i + 1] == '\n') ? 2u : 1u;
                ended = 1;
                break;
            }
            if (row == line)
                out[k] = c < 32 || c > 126 ? '.' : c;
            k++;
            i++;
        }
        /* a line of exactly `cols` characters followed by a line end: one line */
        if (!ended && k == cols && i < n && (e->text[i] == '\r' || e->text[i] == '\n'))
            i += (e->text[i] == '\r' && i + 1 < n && e->text[i + 1] == '\n') ? 2u : 1u;
        if (row == line) {
            out[k] = 0;
            return k > 0 || ended;
        }
        if (i >= n)
            return 0;
        row++;
    }
}
