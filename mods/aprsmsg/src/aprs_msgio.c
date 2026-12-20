/* SPDX-License-Identifier: MIT */
/* APRS MSG: between the module and the message rules (aprs_msgio.h). */
#include <stdint.h>
#include "ic705.h"
#include "../../aprs/src/aprs_msgio.h"

#define HEARD_Q 4u

struct heard {
    char from[10], to[10], id[6], text[MSG_TEXT + 1u];
    uint8_t n, ack;
};

struct io {
    struct aprs_msg m;
    struct heard q[HEARD_Q];
    char new_to[10], new_text[MSG_TEXT + 1u];
};

volatile uint32_t aprs_msg_gen, aprs_msg_unread, aprs_msg_count, aprs_msg_heard_n, aprs_msg_dropped;
static struct io *io;
static volatile uint32_t q_head, q_tail, new_req, cancel_req, read_req;
static uint32_t secs, prev, rem;

int msgio_init(const char *mycall, uint32_t first_no)
{
    struct io *p = (struct io *)ic_alloc(sizeof(struct io));
    if (!p)
        return 0;
    aprs_msg_init(&p->m, mycall, first_no);
    io = p;
    return 1;
}

static void copy(char *o, const char *s, uint32_t max)
{
    uint32_t i = 0;
    for (; s[i] && i < max; i++)
        o[i] = s[i];
    o[i] = 0;
}

void msgio_heard(const struct aprs_ax25 *x, const struct aprs_info *info)
{
    if (!io || info->kind != APRS_K_MESSAGE)
        return;
    const uint32_t h = q_head;
    if (h - q_tail >= HEARD_Q) {
        aprs_msg_dropped++;
        return;
    }
    struct heard *e = &io->q[h % HEARD_Q];
    aprs_call_text(&x->a[1], e->from);
    copy(e->to, info->name, 9);
    copy(e->id, info->msg_id, 5);
    uint32_t n = info->text_len < MSG_TEXT ? info->text_len : MSG_TEXT;
    for (uint32_t i = 0; i < n; i++)
        e->text[i] = (char)x->info[info->text_at + i];
    e->text[n] = 0;
    e->n = (uint8_t)n;
    e->ack = info->msg_ack;
    q_head = h + 1u;
}

void msgio_tick(uint32_t samples, uint32_t hh, uint32_t mm, uint32_t tx_on)
{
    if (!io)
        return;
    /* seconds from the sample count: they go on when the count wraps */
    rem += samples - prev;
    prev = samples;
    secs += rem / 9600u;
    rem %= 9600u;
    struct aprs_msg *m = &io->m;
    while (q_tail != q_head) {
        const struct heard *e = &io->q[q_tail % HEARD_Q];
        const int r = aprs_msg_heard(m, e->from, e->to, e->text, e->n, e->id, e->ack, secs, hh, mm);
        if (r != MSG_H_NOT_MINE) {
            aprs_msg_heard_n++;
            ic_log_u32("aprs.msg_heard", (uint32_t)r);
        }
        q_tail++;
    }
    if (new_req) {
        ic_log_u32("aprs.msg_new", (uint32_t)aprs_msg_new(m, io->new_to, io->new_text, secs, hh, mm));
        new_req = 0;
    }
    if (cancel_req) {
        aprs_msg_cancel(m, cancel_req - 1u);
        cancel_req = 0;
    }
    if (read_req) {
        aprs_msg_read(m, read_req - 1u);
        read_req = 0;
    }
    if (!tx_on)
        aprs_msg_drop_acks(m);
    aprs_msg_tick(m, secs);
    aprs_msg_gen = m->gen;
    aprs_msg_unread = m->unread;
    aprs_msg_count = m->n;
}

void msgio_new(const char *to, const char *text)
{
    if (!io || new_req)
        return;
    copy(io->new_to, to, 9);
    copy(io->new_text, text, MSG_TEXT);
    new_req = 1;
}

void msgio_cancel(uint32_t i)
{
    cancel_req = i + 1u;
}

void msgio_read(uint32_t i)
{
    read_req = i + 1u;
}

const struct aprs_msg *msgio_state(void)
{
    return io ? &io->m : 0;
}

uint32_t msgio_take(char *info, uint32_t *token)
{
    return io ? aprs_msg_next(&io->m, secs, info, token) : 0u;
}

void msgio_sent(uint32_t token)
{
    if (io) {
        aprs_msg_sent(&io->m, token, secs);
        ic_log_u32("aprs.msg_sent", token);
    }
}
