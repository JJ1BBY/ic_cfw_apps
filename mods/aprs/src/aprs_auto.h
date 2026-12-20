/* SPDX-License-Identifier: MIT */
/* APRS PLUS (mods/aprsplus): when the next beacon by itself is due. Plain C,
 * no SDK: the code is mods/aprsplus/src/aprs_auto.c and runs on a PC too (tests/host).
 * Only the header is here, for the send engine shared with APRS RX (aprs_send.c compiles the
 * calls in only when the module has the setting "beacon").
 *
 * It decides nothing but "the time has come": the send engine's own checks (the call sign, the
 * frequency, the position, the channel, the limits) and its one way of keying the radio are
 * used as for a beacon by hand. One flag, not a count: after a long wait exactly one beacon
 * goes out, and the next interval is counted from the moment that one was keyed. */
#ifndef APRS_AUTO_H
#define APRS_AUTO_H
#include <stdint.h>

struct aprs_auto {
    uint32_t on, due;
    uint32_t have_last, last;                /* the last beacon keyed (any: by hand or by itself) */
    uint32_t interval;
};

/* every tick: the switch and the interval (in the units of `now`, which may wrap) */
void aprs_auto_set(struct aprs_auto *a, uint32_t on, uint32_t interval, uint32_t now);
/* 1: a beacon is due (stays 1 until aprs_auto_keyed) */
uint32_t aprs_auto_due(struct aprs_auto *a, uint32_t now);
/* a beacon was keyed at t */
void aprs_auto_keyed(struct aprs_auto *a, uint32_t t);
/* until the next is due (0: due, or off) */
uint32_t aprs_auto_left(const struct aprs_auto *a, uint32_t now);

#endif
