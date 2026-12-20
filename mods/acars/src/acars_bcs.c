/* SPDX-License-Identifier: MIT */
/* The block check of an ACARS frame with a rule given by the caller. Every
 * part of the rule is a parameter, so that recordings could decide it
 * (tools/acars/bcsfind.py); acars_bcs_vhf is the rule they decided (acars_rx.h). */
#include "acars_rx.h"

const struct acars_bcs_rule acars_bcs_vhf = {
    .poly = 0x1021, .init = 0, .xorout = 0, .reflect = 1,
    .skip_soh = 1, .skip_suffix = 0, .strip_parity = 0, .hi_first = 0,
};

static uint16_t rev16(uint16_t v)
{
    uint16_t r = 0;
    for (int i = 0; i < 16; i++)
        if (v & (1u << i))
            r |= (uint16_t)(0x8000u >> i);
    return r;
}

uint16_t acars_bcs_calc(const uint8_t *p, uint32_t n, const struct acars_bcs_rule *r)
{
    uint16_t crc;
    if (r->reflect) {
        const uint16_t poly = rev16(r->poly);
        crc = rev16(r->init);
        for (uint32_t i = 0; i < n; i++) {
            crc ^= r->strip_parity ? (p[i] & 0x7Fu) : p[i];
            for (int b = 0; b < 8; b++)
                crc = crc & 1u ? (uint16_t)((crc >> 1) ^ poly) : (uint16_t)(crc >> 1);
        }
    } else {
        crc = r->init;
        for (uint32_t i = 0; i < n; i++) {
            crc ^= (uint16_t)((r->strip_parity ? (p[i] & 0x7Fu) : p[i]) << 8);
            for (int b = 0; b < 8; b++)
                crc = crc & 0x8000u ? (uint16_t)((crc << 1) ^ r->poly) : (uint16_t)(crc << 1);
        }
    }
    return crc ^ r->xorout;
}

int acars_bcs_ok(const struct acars_frame *f, const struct acars_bcs_rule *r)
{
    uint32_t from = r->skip_soh ? 1u : 0u;
    uint32_t to = f->len - (r->skip_suffix ? 1u : 0u);
    if (to < from)
        return 0;
    uint16_t c = acars_bcs_calc(f->raw + from, to - from, r);
    uint16_t got = r->hi_first ? (uint16_t)(f->bcs[0] << 8 | f->bcs[1]) : (uint16_t)(f->bcs[1] << 8 | f->bcs[0]);
    return c == got;
}
