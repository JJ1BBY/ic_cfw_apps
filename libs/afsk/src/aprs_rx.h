/* SPDX-License-Identifier: MIT */
/* APRS on VHF (1200 bit/s AFSK, Bell 202 tones in FM audio): from receive
 * audio to AX.25 frames whose FCS is right. Pure C: integers only, no SDK
 * calls, no C library. The same files run on the PC (tests/test_aprs.py) and
 * in the module. Written from the AX.25 v2.2 and APRS 1.0.1 documents, RFC
 * 1662 and public descriptions (Wikipedia: Bell 202, AX.25, NRZ; 2026-12-15), and
 * our own arithmetic; no other decoder's code was read. 
 *
 * The chain: 48 kHz -> 9.6 kHz (sums of 5, in the audio interrupt) -> the
 * energy of 1200 Hz and 2200 Hz over the last bit (8 samples) -> the larger
 * one -> bit clock -> NRZI (no change = 1) -> HDLC (flags, zero deletion) ->
 * FCS. The plan had a second branch with 2200 Hz weighted up for FM audio
 * whose 2200 Hz comes weaker: measured, it decoded no more frames at any
 * twist, so there is one. APRS_BRANCHES stays a number
 * for trying other branches later.
 *
 * The FCS: AX.25 v2.2 says it is sent bit 15 first; RFC 1662 (HDLC) says low
 * octet first, each octet low bit first. The receiver accepts both and counts
 * which one matched. */
#ifndef APRS_RX_H
#define APRS_RX_H
#include <stdint.h>

#define APRS_DECIM 5                         /* 48 kHz / 5 = 9.6 kHz */
#define APRS_SPB 8                           /* samples a bit at 9.6 kHz, 1200 bit/s */
#define APRS_BRANCHES 1
#define APRS_MAX_FRAME 330                   /* 10 addresses (70) + control + PID + 256 + FCS */
#define APRS_MIN_FRAME 18                    /* 2 addresses + control + PID + FCS */

/* FCS order that matched (aprs_frame.fcs_order) */
enum { APRS_FCS_HDLC = 1, APRS_FCS_MSB = 2 };

struct aprs_hdlc {
    uint32_t last_tone;                      /* NRZI: the tone of the last bit */
    uint32_t ones;                           /* 1 bits in a row */
    uint32_t sh;                             /* the last 8 bits, the newest in bit 7 */
    uint32_t in_frame;
    uint32_t nbits;                          /* bits of the frame so far (zeros deleted) */
    uint32_t cur, curn;                      /* the byte being collected */
    uint16_t len;
    uint8_t buf[APRS_MAX_FRAME];
};

struct aprs_branch {
    uint32_t phase;                          /* bit clock, 0..255 a bit */
    int32_t last_d;                          /* the sign of the last decision */
    struct aprs_hdlc h;
};

struct aprs_frame {
    uint16_t len;                            /* bytes without the FCS */
    uint8_t b[APRS_MAX_FRAME];
    uint8_t fcs_order;                       /* APRS_FCS_HDLC or APRS_FCS_MSB */
    uint8_t branch;                          /* the branch that gave it first */
    uint32_t at;                             /* the 9.6 kHz sample number at its closing flag */
};

struct aprs_rx {
    /* 48 kHz -> 9.6 kHz */
    int32_t dec_sum;
    uint32_t dec_n;
    /* the tone detector: the last APRS_SPB products for each tone, and their sums */
    int32_t pm_i[APRS_SPB], pm_q[APRS_SPB], ps_i[APRS_SPB], ps_q[APRS_SPB];
    int32_t sm_i, sm_q, ss_i, ss_q;
    uint32_t k;                              /* sample number (9.6 kHz) */
    struct aprs_branch br[APRS_BRANCHES];
    /* the frame given out (valid until the next sample), and the last one for duplicates */
    struct aprs_frame f;
    uint16_t last_crc;
    uint32_t last_at, last_len;
    /* counters */
    uint32_t frames;                         /* good frames given out */
    uint32_t dups;                           /* good frames dropped as the same as the last one */
    uint32_t bad_fcs;                        /* frames of the right size whose FCS fitted no order */
    uint32_t fcs_hdlc, fcs_msb;              /* which FCS order matched */
    uint32_t by_branch[APRS_BRANCHES];       /* good frames each branch found first */
    /* a packet on the channel ("listen first"): set by two flags in a row
     * (a preamble or the gap between frames), dropped by seven 1 bits (the end of the signal) */
    uint32_t bits, flag_bit;                 /* bits decided; the bit of the last flag */
    uint32_t dcd, dcd_at, dcd_seen;         /* busy; the sample of its last flag (busy 0.3 s after it) */
};

/* 1 while a packet seems to be on the channel (aprs_rx_sample keeps it) */
int aprs_rx_busy(const struct aprs_rx *rx);

void aprs_rx_init(struct aprs_rx *rx);
/* 48 kHz in (the module's audio.rx block: 36 samples), 9.6 kHz out: returns
 * how many were written to out (n / 5 with the rest kept). Sums only: short
 * enough for the interrupt. */
uint32_t aprs_decim(struct aprs_rx *rx, const int16_t *in, uint32_t n, int16_t *out);
/* one 9.6 kHz sample (as aprs_decim gives it). Returns 1 when a good frame is
 * complete: rx->f holds it until the next call. */
int aprs_rx_sample(struct aprs_rx *rx, int32_t x);

/* the FCS of AX.25 / HDLC (ISO 3309, RFC 1662): x^16 + x^12 + x^5 + 1,
 * reflected, start 0xFFFF, the result inverted */
uint16_t aprs_fcs(const uint8_t *p, uint32_t n);

#endif
