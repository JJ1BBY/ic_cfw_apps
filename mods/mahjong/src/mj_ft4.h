/* SPDX-License-Identifier: MIT */
/* The FT4 table's signal: standard FT4
 * through ft8_lib (third_party/ft8_lib, MIT). The mahjong messages ride in the type 0.5 (telemetry)
 * message's 71 bits; call signs go in the standard messages (type 1, type 0.0 free text).
 * The same C on the PC (tests/host/mj_ft4_test.c) and, later, in the part MJFT4.ICP. */
#ifndef MJ_FT4_H
#define MJ_FT4_H
#include <stdint.h>

#define MJF_NN 105            /* FT4 channel symbols */
#define MJF_SPS 384           /* samples a symbol at 8 kHz (0.048 s) */
#define MJF_RATE 8000
#define MJF_WAVE (MJF_NN * MJF_SPS)   /* 40,320 samples, 5.04 s */
#define MJF_SLOT 60000        /* 7.5 s at 8 kHz */
#define MJF_START 4000        /* the signal starts 0.5 s into the slot */

/* seats' lowest tones, Hz (east, south, west, north) */


/* message kinds */
enum {
    MJF_K_JOIN, MJF_K_TABLE, MJF_K_RULES, MJF_K_COMMIT, MJF_K_REVEAL, MJF_K_HAND, MJF_K_DISCARD,
    MJF_K_ANSWER, MJF_K_DECIDE, MJF_K_KAN, MJF_K_WIN, MJF_K_DRAW, MJF_K_SCORE, MJF_K_RESEND,
    MJF_K_PAUSE, MJF_K_SPARE
};

/* a message: 71 bits, bit 0 first (the spec's positions), right-aligned in 9 bytes as ft8_lib
 * takes telemetry (byte 0's top bit unused) */
typedef struct { uint8_t b[9]; } mjf_msg;

void mjf_put(mjf_msg *m, int pos, int nbits, uint32_t v);   /* nbits <= 32 */
uint32_t mjf_get(const mjf_msg *m, int pos, int nbits);
void mjf_common(mjf_msg *m, uint32_t table, uint32_t kind, uint32_t seat, uint32_t seq);   /* positions 0..21 */

/* tones of a message: 0 ok, -1 not encodable */
int mjf_tones_msg(const mjf_msg *m, uint8_t tones[MJF_NN]);
int mjf_tones_text(const char *text, uint8_t tones[MJF_NN]);   /* "CQ MJ JA1AAA PM95", "JA1AAA MJ" */

/* the FT4 waveform (GFSK, BT 1) at 8 kHz: MJF_WAVE samples, amplitude 1, lowest tone f0; made a
 * sample at a time (mjf_gen_*), or all at once (mjf_synth) */
typedef struct { uint8_t tones[MJF_NN]; float f0, phi; int k; } mjf_gen;
void mjf_gen_start(mjf_gen *s, const uint8_t tones[MJF_NN], float f0);
float mjf_gen_next(mjf_gen *s);   /* 0 after MJF_WAVE samples */
void mjf_synth(const uint8_t tones[MJF_NN], float f0, float *out);

/* the receiver: ft8_lib's monitor over [f_min, f_max] Hz of 8 kHz audio */
typedef struct mjf_rx mjf_rx;
typedef void (*mjf_heard_fn)(void *ctx, int is_msg, const mjf_msg *m, const char *text, float hz, float sec);
mjf_rx *mjf_rx_new(float f_min, float f_max);
void mjf_rx_tune(mjf_rx *r, float f_min);   /* another range as wide, between slots */
int mjf_rx_frame(const mjf_rx *r);                 /* samples a call to mjf_rx_feed takes */
void mjf_rx_feed(mjf_rx *r, const float *frame);
int mjf_rx_decode(mjf_rx *r, mjf_heard_fn fn, void *ctx);   /* the slot so far; then ready for the next */
uint32_t mjf_rx_bytes(const mjf_rx *r);            /* the waterfall's bytes (tests, notes) */
#endif
