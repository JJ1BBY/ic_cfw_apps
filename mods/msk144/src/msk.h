/* SPDX-License-Identifier: MIT */
/* MSK144 reception for strong pings, from what
 * was worked out of received signals (no WSJT-X code):
 * - MSK, 2000 baud, carrier 1500 Hz, offset QPSK with half-sine pulses, even
 *   bits on Q and odd on I (QEX 2017);
 * - frames of 144 bits: SYNC(8) D48 SYNC(8) D80, SYNC = 01110010;
 * - codeword D48 + D80: 77 message bits (the FT8 form), CRC-13 (0x15D7, over
 *   the message and 6 zero bits), 38 parity bits (not used: a frame counts
 *   only when its CRC is right).
 * Floating point: worker thread only. */
#ifndef MSK144_MSK_H
#define MSK144_MSK_H
#include <stdint.h>

#define MSK_RATE 12000
#define MSK_SPS 6                           /* samples a bit at 12 kHz */
#define MSK_FRAME 144
#define MSK_MAX_SEG 4800                    /* 0.4 s (5.5 frames): a longer ping is decoded in pieces */
#define MSK_MAX_BITS (MSK_MAX_SEG / MSK_SPS)

/* ---- the ping detector (10 ms blocks of power against a floor) ---- */
struct msk_det {
    float floor, acc;
    uint32_t n, warm, over, under, in, blocks, start;
    float thr;                              /* power ratio (not dB) */
    float peak;
};
void msk_det_init(struct msk_det *d, float thr_db);
/* one sample; returns 1 when a ping ended: *start_block and *blocks set
 * (10 ms blocks, counted from the start of the stream) */
int msk_det_sample(struct msk_det *d, float x, uint32_t *start_block, uint32_t *nblocks, float *peak_db);

/* ---- decoding one ping ---- */
struct msk_result {
    uint8_t cw[128];                        /* the codeword, one bit a byte */
    float fc;                               /* the carrier, Hz */
    uint32_t frames;                        /* frames whose CRC was right (or 0: folded) */
};
/* work: MSK_WORK floats; on entry its first n hold the ping's samples (12 kHz,
 * about +-1), n <= MSK_MAX_SEG (they are used up). Returns the number of
 * different messages found (at most max). 4 x 4800 floats = 76,800 bytes. */
#define MSK_WORK (4 * MSK_MAX_SEG)
uint32_t msk_decode(float *work, uint32_t n, struct msk_result *out, uint32_t max);

int msk_crc_ok(const uint8_t *cw);
uint32_t msk_crc13(const uint8_t *msg77);

#endif
