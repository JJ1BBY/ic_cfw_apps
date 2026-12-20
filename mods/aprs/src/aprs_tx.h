/* SPDX-License-Identifier: MIT */
/* APRS transmit, the sound side: a position report as an AX.25 UI frame
 * (APRS 1.0.1 ch. 6 and 8, AX.25 v2.2 3.12) and its Bell 202 AFSK at 8 kHz (the voice TX
 * path's rate, sdk/include/ic705.h IC_AUDIO_TX_RATE), continuous phase, made a few samples at
 * a time. Pure C, integers only; the PC tests decode it with aprs_rx.c. */
#ifndef APRS_TX_H
#define APRS_TX_H
#include <stdint.h>

#define APRS_TX_RATE 8000
#define APRS_TX_MAX 200                     /* frame bytes (addresses, control, PID, info) */

struct aprs_tx_station {
    const char *call;                       /* "JA1ABC-7" */
    const char *path;                       /* "WIDE1-1,WIDE2-1" (up to 8), or "" */
    char sym_table, sym_code;               /* e.g. '/', '>' */
    uint32_t ambiguity;                     /* 0..4 digits blanked (ch. 6), in latitude and longitude */
    const char *comment;                    /* up to 43 printable characters */
};

/* "!DDMM.hhN/DDDMM.hhE$comment": the information field of a position without a timestamp.
 * With ambiguity the digits are cut (not rounded) and written as spaces, in both: the packet
 * then holds nothing finer. Returns its length. */
uint32_t aprs_tx_position_text(int32_t lat_e7, int32_t lon_e7, const struct aprs_tx_station *s, char *out, uint32_t max);
/* the UI frame without FCS (destination APZ705: "experimental", ch. 4). 0 = the call or path
 * is not valid (or too long) */
uint32_t aprs_tx_frame(const struct aprs_tx_station *s, const char *info, uint32_t info_n, uint8_t *out, uint32_t max);
/* 1 = a call sign that may be sent: 1..6 letters and digits with a digit in it, SSID 0..15,
 * and not a placeholder (N0CALL, NOCALL, MYCALL ...) */
int aprs_tx_call_ok(const char *call);

struct aprs_mod {
    uint8_t f[APRS_TX_MAX + 2];             /* the frame and its FCS (low octet first, RFC 1662) */
    uint32_t n;
    uint32_t pre, post;                     /* flags before (TXDELAY) and after */
    uint32_t part;                          /* 0 flags before, 1 frame, 2 flags after, 3 done */
    uint32_t at, ones;                      /* bit position in the part, 1 bits in a row (frame) */
    uint32_t stuff;                         /* 1: a zero is due */
    uint32_t tone;                          /* 1 = mark (1200 Hz) */
    uint32_t phase, clk;                    /* the oscillator; the bit clock (+1200 a sample, a bit at 8000) */
    int32_t amp_mark, amp_space;
    uint32_t samples;                       /* made so far */
};

/* get ready to send frame (without FCS): pre_ms of flags first, 2 flags after; amp the
 * 1200 Hz amplitude (0..32767), space_db10 the 2200 Hz level against it in 0.1 dB (-60..+60) */
void aprs_mod_start(struct aprs_mod *m, const uint8_t *frame, uint32_t n, uint32_t pre_ms, int32_t amp, int32_t space_db10);
/* the next samples (0 after the end); returns how many were sound (the rest are 0) */
uint32_t aprs_mod_samples(struct aprs_mod *m, int16_t *out, uint32_t count);
/* samples the whole sending takes */
uint32_t aprs_mod_length(const struct aprs_mod *m);

#endif
