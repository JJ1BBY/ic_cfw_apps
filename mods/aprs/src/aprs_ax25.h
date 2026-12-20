/* SPDX-License-Identifier: MIT */
/* AX.25 UI frames as APRS uses them (AX.25 v2.2 3.12, APRS 1.0.1 ch. 3-4),
 * and the one-line text form "SRC>DEST,DIGI*,DIGI:info" that PC programs
 * read (often called TNC2; the * after the last digipeater whose H bit is
 * set is that convention, not part of either document). Pure C. */
#ifndef APRS_AX25_H
#define APRS_AX25_H
#include <stdint.h>

#define APRS_MAX_ADDR 10                     /* destination, source, 8 digipeaters */

struct aprs_addr {
    char call[7];                            /* 1..6 characters, no trailing spaces, 0-ended */
    uint8_t ssid;                            /* 0..15 */
    uint8_t h;                               /* digipeaters: the "has been repeated" bit */
};

struct aprs_ax25 {
    uint8_t naddr;                           /* 2..10: [0] destination, [1] source, then digipeaters */
    struct aprs_addr a[APRS_MAX_ADDR];
    char dest6[7];                           /* the destination's 6 characters as sent (Mic-E), 0-ended */
    const uint8_t *info;                     /* points into the frame */
    uint16_t info_len;
};

/* frame without FCS. 0 = a UI frame with PID 0xF0; -1 = bad address field,
 * -2 = another kind of frame (control not 0x03 or PID not 0xF0) */
int aprs_ax25_parse(const uint8_t *b, uint32_t n, struct aprs_ax25 *x);
/* "CALL-SSID" (no "-0"); returns the length; out needs 10 bytes */
uint32_t aprs_call_text(const struct aprs_addr *a, char *out);
/* the text line, without CR LF: header, ':', the information field as it came,
 * except CR and LF written as <0x0d> and <0x0a>. Cut to size - 1 and 0-ended;
 * returns the length. 600 bytes always hold a whole frame. */
uint32_t aprs_tnc2(const struct aprs_ax25 *x, char *out, uint32_t size);

#endif
