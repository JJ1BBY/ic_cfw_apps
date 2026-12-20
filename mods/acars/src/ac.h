/* SPDX-License-Identifier: MIT */
/* ACARS RX List: the aircraft heard, one entry an aircraft, the newest first,
 * each with its last message. Pure C: no SDK calls,
 * no C library. Host-testable (tests/test_acars_list.py). */
#ifndef ACARS_AC_H
#define ACARS_AC_H
#include <stdint.h>
#include "acars_rx.h"

#define AC_MAX 32                           /* aircraft kept; the oldest goes */
#define AC_TEXT 220
#define AC_ROWS 5                           /* rows of the list on the screen */

struct ac_entry {
    char addr[8];                           /* AIRCRAFT: the address field, 7 characters */
    char flight[7];                         /* FLIGHT: 6 characters, or empty */
    char label[3];
    char block;
    uint8_t hh, mm, ss;                     /* TIME: the radio's clock when the last message came */
    uint8_t bad;                            /* the last message had parity errors or a wrong block check (only with show_bad) */
    uint8_t has_pos;                        /* a position was in one of its messages (the last one found is kept) */
    uint8_t flag;                           /* the country's flag in REG.BIN, AC_NO_FLAG = none (the module sets it) */
    uint16_t heading;                       /* degrees, from its last two different positions; AC_NO_HEADING = not known */
    int32_t lat, lon;                       /* 1e-5 degrees */
    uint16_t text_len;
    char text[AC_TEXT];                     /* the last message's text, parity bits off */
};
#define AC_NO_FLAG 0xFFu
#define AC_NO_HEADING 0xFFFFu
#define AC_MOVED 5                          /* 500 m: two positions nearer than this give no heading */
#define AC_REACH_KM 1000u                   /* a position farther than this from the station is not taken */

struct ac_table {
    uint32_t n;                             /* entries in use */
    uint32_t gen;                           /* changes on every add */
    uint8_t order[AC_MAX];                  /* order[0] = the slot heard last */
    struct ac_entry e[AC_MAX];
};

void ac_init(struct ac_table *t);
/* a message: its aircraft's entry is made or renewed and comes first.
 * Returns the slot; *fresh = 1 when the slot now holds another aircraft than
 * before (its flag is then AC_NO_FLAG). own: the station's latitude and
 * longitude (1e-5 degrees) or 0: a position in the text (ac_pos.h) farther
 * than AC_REACH_KM from it is not taken (VHF does not reach that far: a
 * wrong reading). With a second, different position of the same aircraft,
 * its heading is the bearing from the one before. */
uint32_t ac_add(struct ac_table *t, const struct acars_frame *f, const struct acars_msg *m,
                uint32_t hh, uint32_t mm, uint32_t ss, const int32_t *own, int *fresh);
/* the text as lines of `cols` characters for the DETAIL page: CR LF, CR or LF
 * end a line, other characters outside 32..126 become '.'. Line `line`
 * (0..) is written to out (cols + 1 bytes, 0-ended); returns 1, or 0 when
 * the text has no such line. */
int ac_text_line(const struct ac_entry *e, uint32_t cols, uint32_t line, char *out);

#endif
