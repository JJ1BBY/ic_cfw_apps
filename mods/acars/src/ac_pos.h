/* SPDX-License-Identifier: MIT */
/* A position in an ACARS message's text. Only the
 * two shapes seen in public descriptions are taken (airframes.io's acars-message-documentation,
 * 2026-12-12); anything else is "no position":
 *   1. NDDMM.mEDDDMM.m   degrees and minutes with one decimal, the two run
 *                        together (N or S, E or W)
 *   2. N DD.DDD,E DDD.DDD   degrees with three decimals; a comma or a space
 *                        between; the letter may be followed by one space
 *                        (latitude) or up to two (longitude); 1-2 and 1-3
 *                        digits before the point
 * Pure C: no SDK, no C library. */
#ifndef ACARS_AC_POS_H
#define ACARS_AC_POS_H
#include <stdint.h>

/* the first position in text[0..len-1]: 1 and *lat, *lon in 1e-5 degrees
 * (+ = north / east); 0 = none. Latitude over 90, longitude over 180 and
 * minutes of 60 and more are not positions. */
int ac_pos_find(const char *text, uint32_t len, int32_t *lat_e5, int32_t *lon_e5);
/* "35.9724" / "-138.3588" (degrees, up to 5 decimals) -> 1e-5 degrees.
 * 1 = ok; 0 = empty or not a number or outside -limit..limit degrees */
int ac_pos_parse_deg(const char *s, int32_t limit_deg, int32_t *e5);

#endif
