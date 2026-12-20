/* SPDX-License-Identifier: MIT */
/* ACARS (VHF, the MSK in AM audio): from receive audio to frames.
 * Pure C: integers only, no SDK calls, no C library. The same files run on
 * the PC (tests/test_acars.py) and, later, in the module. Written from the
 * public descriptions (Wavecom's ACARS online help, Stanford EE179 Lab 8; 2026-12-12) and our own
 * arithmetic; no decoder's code was read. 
 *
 * The block check sequence (BCS): its rule was not in the pages we could
 * read. The receiver gives the two BCS bytes as received; acars_bcs.c computes
 * a check with a rule the caller gives. acars_bcs_vhf is the one rule that fit
 * every frame of the owner's recordings (28 different frames, 2026-12-12,
 * tools/acars/bcsfind.py). */
#ifndef ACARS_RX_H
#define ACARS_RX_H
#include <stdint.h>

#ifndef ACARS_DECIM
#define ACARS_DECIM 4                       /* 48 kHz / 4 = 12 kHz (2: 24 kHz) */
#endif
#define ACARS_SPB (20 / ACARS_DECIM)        /* samples per bit (2400 bit/s) */
#include "acars_tab.h"

#define ACARS_MAX_RAW 240                   /* SOH .. suffix: 1+1+7+1+2+1+1+220+1 = 235 */
#define ACARS_SYNC_BITS 48                  /* 8 pre-key bits, + * SYN SYN SOH */
#define ACARS_DHIST 512                     /* >= (ACARS_SYNC_BITS - 1) * ACARS_SPB + 2, a power of 2 */

enum { ACARS_SOH = 0x01, ACARS_STX = 0x02, ACARS_ETX = 0x03, ACARS_SYN = 0x16, ACARS_ETB = 0x17, ACARS_DEL = 0x7F };

struct acars_frame {
    uint16_t len;                           /* bytes in raw */
    uint8_t raw[ACARS_MAX_RAW];             /* SOH .. suffix (ETX or ETB), as received: bit 7 is the parity bit */
    uint8_t bcs[2];                         /* the two bytes after the suffix, in the order received */
    uint8_t parity_errors;                  /* characters of raw whose parity is not odd (255 = 255 or more) */
    uint8_t del_ok;                         /* the byte after the BCS was DEL with its parity */
    uint8_t sync_errors;                    /* of the 48 known bits before the frame, how many were wrong (0..3) */
};

struct acars_rx {
    /* 48 kHz -> 12 kHz */
    int32_t dec_sum;
    uint32_t dec_n;
    /* DC out, 1800 Hz -> 0 Hz, low pass */
    int32_t dc;
    uint32_t nco;
    int16_t hi[2 * ACARS_LP_TAPS], hq[2 * ACARS_LP_TAPS];
    uint32_t hpos;
    int32_t zi[ACARS_SPB], zq[ACARS_SPB];   /* the last bit time of the filtered signal */
    uint32_t zpos;
    /* d: + = 2400 Hz, - = 1200 Hz over the last bit time, one value a sample */
    int32_t d[ACARS_DHIST];
    int16_t ai[ACARS_DHIST], aq[ACARS_DHIST];   /* the filtered signal back at the audio's frequency, a sample each */
    uint32_t n;                             /* samples so far (d[(n - 1) % ACARS_DHIST] is the newest) */
    /* search */
    uint32_t cand;                          /* 0 = none; else samples left of the candidate's window */
    int64_t cand_c;
    uint32_t cand_n;
    /* frame */
    uint32_t in_frame;
    uint32_t next;                          /* the sample number of the next bit decision */
    int32_t ri, rq;                         /* the phase a 1 bit has at the end of the bit */
    uint32_t sh, nbits;
    uint32_t tail;                          /* 0 = in the text; 1..3 = BCS and DEL bytes still to come + 1 ... */
    int64_t te, tc, tl;                     /* timing: |d| a sample early, on time, late */
    uint32_t tn;
    struct acars_frame f;
    /* counters (for the screen and the tests) */
    uint32_t syncs;                         /* frames begun */
    uint32_t dropped;                       /* frames that ran to ACARS_MAX_RAW without a suffix */
};

void acars_rx_init(struct acars_rx *rx);
/* 48 kHz in (the module's audio.rx block: 36 samples), 48000 / ACARS_DECIM out:
 * returns how many were written to out (n / ACARS_DECIM, the rest is kept).
 * Short enough for an interrupt: sums only. */
uint32_t acars_decim(struct acars_rx *rx, const int16_t *in, uint32_t n, int16_t *out);
/* one sample at 48000 / ACARS_DECIM. Returns 1 when a frame is complete:
 * rx->f then holds it (SOH .. suffix, BCS, DEL seen or not) until the next
 * sample is given. (No copy: the compiler would call memcpy for one.) */
int acars_rx_sample(struct acars_rx *rx, int32_t x);

/* ---- the block check (acars_bcs.c): see the top ---- */
struct acars_bcs_rule {
    uint16_t poly;                          /* without the x^16 term, e.g. 0x1021 */
    uint16_t init, xorout;
    uint8_t reflect;                        /* 1 = each byte's bit 0 first (and the result that way round) */
    uint8_t skip_soh;                       /* 1 = the check starts after SOH */
    uint8_t skip_suffix;                    /* 1 = the check ends before ETX / ETB */
    uint8_t strip_parity;                   /* 1 = bit 7 of each character taken as 0 */
    uint8_t hi_first;                       /* 1 = the first BCS byte received is the high byte */
};
uint16_t acars_bcs_calc(const uint8_t *p, uint32_t n, const struct acars_bcs_rule *r);
/* 1 = the frame's BCS bytes are what the rule gives */
int acars_bcs_ok(const struct acars_frame *f, const struct acars_bcs_rule *r);
/* The rule found from the owner's recordings: 0x1021, reflected, start 0, no
 * final XOR, from after SOH to the suffix (ETX / ETB) with the parity bits,
 * the low byte received first. */
extern const struct acars_bcs_rule acars_bcs_vhf;

/* ---- the fields (acars_msg.c) ---- */
struct acars_msg {
    char mode;
    char addr[8];                           /* 7 characters and a 0 */
    char ack;
    char label[3];                          /* 2 characters and a 0 */
    char block;
    uint8_t has_stx;                        /* STX was there before the text */
    uint8_t suffix;                         /* ACARS_ETX or ACARS_ETB */
    uint16_t text_at, text_len;             /* the text: f->raw[text_at .. text_at + text_len - 1] (parity bit still on) */
};
/* 0 = ok; -1 = too short or no suffix at the end */
int acars_msg_split(const struct acars_frame *f, struct acars_msg *m);
/* 1 = the character's parity is odd */
int acars_parity_ok(uint8_t c);

#endif
