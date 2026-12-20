/* SPDX-License-Identifier: MIT */
/* METEOR: counting meteor echoes of a distant beacon.
 * The radio receives a CW beacon (for example 53.755 MHz) in USB, so that the
 * beacon is a tone (for example 1000 Hz) when a meteor trail reflects it.
 * Per 10 ms block (Hann window): the power near the tone (three bins, 50 Hz
 * apart: the strongest) against the noise in two bins 300 Hz away. The noise
 * is a slow average (about 2 s), quick to follow when the noise bins
 * themselves jump (the receiver's noise came up: not an echo, which is in the
 * tone's bins only). An
 * echo starts after ECHO_START blocks over the threshold and ends after
 * ECHO_END blocks under it less ECHO_HYST dB. Floating point: worker only. */
#ifndef METEOR_ECHO_H
#define METEOR_ECHO_H
#include <stdint.h>

/* the kinds: a beacon's tone (above), or WIDE: any signal in the receiver's
 * pass band (MSK144 and other digital pings): the power of the whole block
 * against the noise floor (followed down quickly, up slowly) */
enum { ECHO_TONE = 0, ECHO_WIDE = 1 };

#define ECHO_BINS 5                         /* tone-50, tone, tone+50, tone-300, tone+300 */
#define ECHO_START 2
#define ECHO_END 3
#define ECHO_HYST 2.0
#define ECHO_MAX_MS 60000u                  /* longer: ended there (one echo) */

struct echo_event {
    uint32_t start_block;                   /* the block it began in */
    uint32_t ms;                            /* how long */
    float peak_db;                          /* the highest signal-to-noise ratio */
};

struct echo_det {
    float c[ECHO_BINS], s[ECHO_BINS];       /* the oscillators (unit phasors) */
    float wc[ECHO_BINS], ws[ECHO_BINS];     /* their step per sample */
    float i[ECHO_BINS], q[ECHO_BINS];       /* sums over the block */
    uint32_t n, block_len;
    float win_step;                         /* the Hann window: its phase step per sample */
    float wsum2;                            /* the window's sum, squared (the power's scale) */
    uint32_t blocks;                        /* blocks since the start */
    float noise;                            /* the slow average of the noise bins' power */
    uint32_t warm;                          /* blocks before the noise is trusted */
    float thr_db, snr_db;                   /* the threshold; the last block's ratio */
    uint32_t over, under, in, start, ms_block;
    float peak;
    uint32_t kind;                          /* ECHO_TONE / ECHO_WIDE */
    float wide;                             /* WIDE: the block's power sum */
};

void echo_init(struct echo_det *d, float rate_hz, float tone_hz, float thr_db);
/* the same, for a kind (ECHO_TONE uses tone_hz; ECHO_WIDE ignores it) */
void echo_init_kind(struct echo_det *d, uint32_t kind, float rate_hz, float tone_hz, float thr_db);
/* one sample; 1 when an echo ended (*ev filled) */
int echo_sample(struct echo_det *d, float x, struct echo_event *ev);

#endif
