/* SPDX-License-Identifier: MIT */
/* APRS messages: the rules (aprs_msg.h). */
#include "../../aprs/src/aprs_msg.h"

#define GIVE_UP_AFTER 240u                    /* s after the last try */
#define NO_ID_SAME 60u                        /* a message without a number: a copy within this is the same */

static char up(char c)
{
    return c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
}

static void copy_up(char *o, const char *s, uint32_t max)
{
    uint32_t i = 0;
    for (; s && s[i] && i < max; i++)
        o[i] = up(s[i]);
    o[i] = 0;
}

static int same_call(const char *a, const char *b)
{
    while (*a && up(*a) == up(*b)) {
        a++;
        b++;
    }
    return !*a && !*b;
}

/* a struct copied byte by byte (no C library on the radio) */
static void move(void *d, const void *s, uint32_t n)
{
    char *o = (char *)d;
    const char *i = (const char *)s;
    while (n--)
        *o++ = *i++;
}

static int same(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

void aprs_msg_init(struct aprs_msg *m, const char *mycall, uint32_t first_no)
{
    char *z = (char *)m;
    for (uint32_t i = 0; i < sizeof *m; i++)
        z[i] = 0;
    copy_up(m->my, mycall, sizeof m->my - 1u);
    m->next_no = first_no % 99999u + 1u;
}

int aprs_msg_text_ok(const char *t)
{
    uint32_t n = 0;
    for (; t && t[n]; n++)
        if (n >= MSG_TEXT || t[n] < 0x20 || t[n] > 0x7E || t[n] == '|' || t[n] == '~' || t[n] == '{')
            return 0;
    return n > 0;
}

int aprs_msg_call_ok(const char *c)
{
    uint32_t i = 0;
    while (c && ((up(c[i]) >= 'A' && up(c[i]) <= 'Z') || (c[i] >= '0' && c[i] <= '9')))
        i++;
    if (!c || i < 1u || i > 6u)
        return 0;
    if (!c[i])
        return 1;
    if (c[i] != '-' || c[i + 1] < '0' || c[i + 1] > '9')
        return 0;
    uint32_t v = (uint32_t)(c[i + 1] - '0'), k = i + 2u;
    if (c[k] >= '0' && c[k] <= '9')
        v = v * 10u + (uint32_t)(c[k++] - '0');
    return !c[k] && v >= 1u && v <= 15u && !(c[i + 1] == '0');
}

/* room for one more: the oldest that is not waiting goes (else the oldest) */
static struct aprs_msg_item *add(struct aprs_msg *m)
{
    if (m->n >= MSG_KEEP) {
        uint32_t out = 0;
        while (out < m->n && (m->item[out].state == MSG_QUEUED || m->item[out].state == MSG_SENT))
            out++;
        if (out >= m->n)
            out = 0;
        if (m->item[out].unread && m->unread)
            m->unread--;
        for (uint32_t i = out; i + 1u < m->n; i++)
            move(&m->item[i], &m->item[i + 1u], sizeof m->item[i]);
        m->n--;
    }
    struct aprs_msg_item *e = &m->item[m->n++];
    char *z = (char *)e;
    for (uint32_t i = 0; i < sizeof *e; i++)
        z[i] = 0;
    return e;
}

/* an acknowledgement owed to (peer, id): at once, or 30 s after the last one of the same */
static void owe(struct aprs_msg *m, const char *peer, const char *id, uint32_t now)
{
    struct aprs_msg_ack *a = 0, *old = 0;
    for (uint32_t i = 0; i < MSG_ACKS && !a; i++)
        if (m->ack[i].used && same_call(m->ack[i].peer, peer) && same(m->ack[i].id, id))
            a = &m->ack[i];
    /* a place to take: a free one, else one not owed and sent the longest ago, else the first */
    for (uint32_t i = 0; i < MSG_ACKS && !a; i++) {
        struct aprs_msg_ack *k = &m->ack[i];
        if (!k->used) {
            old = k;
            break;
        }
        if (!k->due && (!old || (int32_t)(k->t_sent - old->t_sent) < 0))
            old = k;
    }
    if (!a) {
        a = old ? old : &m->ack[0];
        copy_up(a->peer, peer, 9);
        copy_up(a->id, id, 5);
        a->used = 1;
        a->sent_once = 0;
        a->t_sent = now;
    }
    a->due = 1;
}

int aprs_msg_heard(struct aprs_msg *m, const char *from, const char *to, const char *text, uint32_t text_len,
                   const char *id, int ack, uint32_t now, uint32_t hh, uint32_t mm)
{
    if (!m->my[0] || !same_call(to, m->my))
        return MSG_H_NOT_MINE;
    if (ack) {
        /* for a message of ours to that station, with that number, still waiting */
        for (uint32_t i = 0; i < m->n; i++) {
            struct aprs_msg_item *e = &m->item[i];
            if (e->state == MSG_SENT && same_call(e->peer, from) && same(e->id, id)) {
                e->state = ack == 1 ? MSG_ACKED : MSG_REJECTED;
                m->gen++;
                return ack == 1 ? MSG_H_ACK : MSG_H_REJ;
            }
        }
        return MSG_H_STRAY;
    }
    char t[MSG_TEXT + 1u];
    uint32_t n = 0;
    for (; n < text_len && n < MSG_TEXT; n++)
        t[n] = text[n] >= 0x20 && text[n] <= 0x7E ? text[n] : '?';
    t[n] = 0;
    const int numbered = id && id[0];
    for (uint32_t i = 0; i < m->n; i++) {
        struct aprs_msg_item *e = &m->item[i];
        if (e->state == MSG_IN && same_call(e->peer, from) && same(e->id, numbered ? id : "") && same(e->text, t)
            && (numbered || now - e->t < NO_ID_SAME)) {
            if (numbered)
                owe(m, from, id, now);        /* every copy is acknowledged */
            return MSG_H_AGAIN;
        }
    }
    struct aprs_msg_item *e = add(m);
    copy_up(e->peer, from, 9);
    copy_up(e->id, numbered ? id : "", 5);
    for (uint32_t i = 0; i <= n; i++)
        e->text[i] = t[i];
    e->state = MSG_IN;
    e->unread = 1;
    e->hh = (uint8_t)hh;
    e->mm = (uint8_t)mm;
    e->t = now;
    m->unread++;
    m->gen++;
    if (numbered)
        owe(m, from, id, now);
    return MSG_H_NEW;
}

int aprs_msg_new(struct aprs_msg *m, const char *to, const char *text, uint32_t now, uint32_t hh, uint32_t mm)
{
    if (!m->my[0] || !aprs_msg_call_ok(to) || !aprs_msg_text_ok(text))
        return -1;
    struct aprs_msg_item *e = add(m);
    copy_up(e->peer, to, 9);
    uint32_t i = 0;
    for (; text[i]; i++)
        e->text[i] = text[i];
    e->text[i] = 0;
    /* the number as decimal digits */
    char d[6];
    uint32_t v = m->next_no, k = 0;
    do {
        d[k++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    for (i = 0; i < k; i++)
        e->id[i] = d[k - 1u - i];
    e->id[k] = 0;
    m->next_no = m->next_no % 99999u + 1u;
    e->state = MSG_QUEUED;
    e->hh = (uint8_t)hh;
    e->mm = (uint8_t)mm;
    e->t = now;
    e->t_next = now;
    m->gen++;
    return (int)(m->n - 1u);
}

int aprs_msg_cancel(struct aprs_msg *m, uint32_t i)
{
    if (i >= m->n || (m->item[i].state != MSG_QUEUED && m->item[i].state != MSG_SENT))
        return 0;
    m->item[i].state = MSG_CANCELLED;
    m->gen++;
    return 1;
}

void aprs_msg_read(struct aprs_msg *m, uint32_t i)
{
    if (i < m->n && m->item[i].unread) {
        m->item[i].unread = 0;
        if (m->unread)
            m->unread--;
        m->gen++;
    }
}

static uint32_t head(char *out, const char *to)
{
    uint32_t k = 0, i = 0;
    out[k++] = ':';
    for (; to[i] && i < 9u; i++)
        out[k++] = to[i];
    for (; i < 9u; i++)
        out[k++] = ' ';
    out[k++] = ':';
    return k;
}

static int ack_ready(const struct aprs_msg_ack *a, uint32_t now)
{
    return a->used && a->due && (!a->sent_once || now - a->t_sent >= MSG_ACK_GAP);
}

uint32_t aprs_msg_next(struct aprs_msg *m, uint32_t now, char *out, uint32_t *token)
{
    for (uint32_t i = 0; i < MSG_ACKS; i++) {
        const struct aprs_msg_ack *a = &m->ack[i];
        if (ack_ready(a, now)) {
            uint32_t k = head(out, a->peer);
            out[k++] = 'a';
            out[k++] = 'c';
            out[k++] = 'k';
            for (const char *p = a->id; *p; p++)
                out[k++] = *p;
            out[k] = 0;
            *token = 0x100u + i;
            return k;
        }
    }
    for (uint32_t i = 0; i < m->n; i++) {
        const struct aprs_msg_item *e = &m->item[i];
        const int first = e->state == MSG_QUEUED;
        if ((first || (e->state == MSG_SENT && e->tries < MSG_TRIES)) && (int32_t)(now - e->t_next) >= 0) {
            uint32_t k = head(out, e->peer);
            for (const char *p = e->text; *p; p++)
                out[k++] = *p;
            out[k++] = '{';
            for (const char *p = e->id; *p; p++)
                out[k++] = *p;
            out[k] = 0;
            *token = i;
            return k;
        }
    }
    return 0;
}

void aprs_msg_sent(struct aprs_msg *m, uint32_t token, uint32_t now)
{
    if (token >= 0x100u) {
        struct aprs_msg_ack *a = token - 0x100u < MSG_ACKS ? &m->ack[token - 0x100u] : 0;
        if (a && a->used) {
            a->due = 0;
            a->sent_once = 1;
            a->t_sent = now;
        }
        return;
    }
    if (token >= m->n)
        return;
    struct aprs_msg_item *e = &m->item[token];
    if (e->state != MSG_QUEUED && e->state != MSG_SENT)
        return;
    static const uint16_t wait[MSG_TRIES] = {30, 60, 120, 240, GIVE_UP_AFTER};
    e->state = MSG_SENT;
    e->t = now;
    e->t_next = now + wait[e->tries < MSG_TRIES ? e->tries : MSG_TRIES - 1u];
    e->tries++;
    m->gen++;
}

void aprs_msg_tick(struct aprs_msg *m, uint32_t now)
{
    for (uint32_t i = 0; i < m->n; i++) {
        struct aprs_msg_item *e = &m->item[i];
        if (e->state == MSG_SENT && e->tries >= MSG_TRIES && (int32_t)(now - e->t_next) >= 0) {
            e->state = MSG_GAVE_UP;
            m->gen++;
        }
    }
}

void aprs_msg_drop_acks(struct aprs_msg *m)
{
    for (uint32_t i = 0; i < MSG_ACKS; i++)
        m->ack[i].due = 0;
}

int aprs_msg_busy(const struct aprs_msg *m)
{
    for (uint32_t i = 0; i < m->n; i++)
        if (m->item[i].state == MSG_QUEUED || m->item[i].state == MSG_SENT)
            return 1;
    for (uint32_t i = 0; i < MSG_ACKS; i++)
        if (m->ack[i].used && m->ack[i].due)
            return 1;
    return 0;
}
