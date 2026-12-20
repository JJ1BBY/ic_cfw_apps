/* SPDX-License-Identifier: MIT */
/* The fields of an ACARS frame (acars_rx.h): SOH, mode, address (7), ack,
 * label (2), block, then STX and the text, then ETX or ETB. Whether STX is
 * there when there is no text is not settled: both
 * are taken. */
#include "acars_rx.h"

int acars_msg_split(const struct acars_frame *f, struct acars_msg *m)
{
    const uint8_t *r = f->raw;
    if (f->len < 14)                        /* SOH mode addr*7 ack label*2 block suffix */
        return -1;
    uint8_t last = r[f->len - 1] & 0x7F;
    if (last != ACARS_ETX && last != ACARS_ETB)
        return -1;
    m->mode = (char)(r[1] & 0x7F);
    for (int i = 0; i < 7; i++)
        m->addr[i] = (char)(r[2 + i] & 0x7F);
    m->addr[7] = 0;
    m->ack = (char)(r[9] & 0x7F);
    m->label[0] = (char)(r[10] & 0x7F);
    m->label[1] = (char)(r[11] & 0x7F);
    m->label[2] = 0;
    m->block = (char)(r[12] & 0x7F);
    m->suffix = last;
    m->has_stx = f->len > 14 && (r[13] & 0x7F) == ACARS_STX;
    m->text_at = m->has_stx ? 14 : 13;
    m->text_len = (uint16_t)(f->len - 1 - m->text_at);
    return 0;
}
