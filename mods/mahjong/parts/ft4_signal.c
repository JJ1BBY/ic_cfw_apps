/* SPDX-License-Identifier: MIT */
/* The FT4 table's signal (mj_ft4.h): messages, tones, waveform and receiver on ft8_lib. */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "mj_ft4.h"
#include "ft8/message.h"
#include "ft8/encode.h"
#include "ft8/decode.h"
#include "ft8/constants.h"
#include "common/monitor.h"


/* position p of the 71 bits is bit p + 1 of the 72 (byte 0's top bit unused) */
void mjf_put(mjf_msg *m, int pos, int nbits, uint32_t v)
{
    int i;
    for (i = 0; i < nbits; i++) {
        int q = pos + i + 1;
        uint8_t bit = (uint8_t)(0x80u >> (q & 7));
        if (v >> (nbits - 1 - i) & 1u) m->b[q >> 3] |= bit;
        else m->b[q >> 3] &= (uint8_t)~bit;
    }
}

uint32_t mjf_get(const mjf_msg *m, int pos, int nbits)
{
    uint32_t v = 0;
    int i;
    for (i = 0; i < nbits; i++) {
        int q = pos + i + 1;
        v = v << 1 | (uint32_t)(m->b[q >> 3] >> (7 - (q & 7)) & 1u);
    }
    return v;
}

void mjf_common(mjf_msg *m, uint32_t table, uint32_t kind, uint32_t seat, uint32_t seq)
{
    mjf_put(m, 0, 10, table);
    mjf_put(m, 10, 4, kind);
    mjf_put(m, 14, 2, seat);
    mjf_put(m, 16, 6, seq);
}

static void tones_of(const ftx_message_t *fm, uint8_t tones[MJF_NN]) { ft4_encode(fm->payload, tones); }

int mjf_tones_msg(const mjf_msg *m, uint8_t tones[MJF_NN])
{
    ftx_message_t fm;
    memset(&fm, 0, sizeof fm);
    if (ftx_message_encode_telemetry(&fm, m->b) != FTX_MESSAGE_RC_OK) return -1;
    /* i3.n3 = 0.5: bit 71 (byte 8's last) and bits 72..76 (byte 9's top five) are n3 = 101, i3 = 000 */
    fm.payload[8] |= 0x01u;
    fm.payload[9] = 0x40u;
    tones_of(&fm, tones);
    return 0;
}

int mjf_tones_text(const char *text, uint8_t tones[MJF_NN])
{
    ftx_message_t fm;
    memset(&fm, 0, sizeof fm);
    if (ftx_message_encode(&fm, NULL, text) != FTX_MESSAGE_RC_OK) return -1;
    tones_of(&fm, tones);
    return 0;
}

/* GFSK (BT 1, h 1): the frequency of each symbol smoothed by a Gaussian pulse 3 symbols long, the
 * phase summed; the first and last symbol ramped (the standard's form, as ft8_lib's demo/gen_ft8.c).
 * Made one sample at a time (the radio's audio.tx hook takes it so): the pulse table and the state
 * only, no buffer of the wave. */
#define GFSK_K 5.336446f   /* pi * sqrt(2 / ln 2) */
#define TWO_PI 6.2831853f
static float *pulse;                     /* 4.6 KB: from malloc (kept by the part's malloc), not the part's room */

void mjf_gen_start(mjf_gen *s, const uint8_t tones[MJF_NN], float f0)
{
    int i;
    if (!pulse) {
        pulse = (float *)malloc(3 * MJF_SPS * sizeof(float));
        if (!pulse) { s->k = MJF_WAVE; return; }            /* no memory: nothing is made */
        for (i = 0; i < 3 * MJF_SPS; i++) {
            float t = i / (float)MJF_SPS - 1.5f;
            pulse[i] = (erff(GFSK_K * (t + 0.5f)) - erff(GFSK_K * (t - 0.5f))) / 2;
        }
    }
    memcpy(s->tones, tones, MJF_NN);
    s->f0 = f0;
    s->k = 0;
    s->phi = 0;
}

/* the phase step at sample j of the extended wave (one dummy symbol before and after) */
static float dphi_at(const mjf_gen *s, int j)
{
    const float peak = TWO_PI / MJF_SPS;
    float d = TWO_PI * s->f0 / MJF_RATE;
    int i;
    for (i = j / MJF_SPS - 2; i <= j / MJF_SPS; i++) {     /* the symbols whose pulse covers j */
        int o = j - i * MJF_SPS;
        int tone;
        if (o < 0 || o >= 3 * MJF_SPS) continue;
        if (i < 0) tone = (i == -1) ? s->tones[0] : -1;      /* the dummy symbol before */
        else if (i < MJF_NN) tone = s->tones[i];
        else tone = (i == MJF_NN) ? s->tones[MJF_NN - 1] : -1;
        if (tone > 0) d += peak * tone * pulse[o];
    }
    return d;
}

float mjf_gen_next(mjf_gen *s)
{
    int k = s->k, ramp = MJF_SPS / 8;
    float out;
    if (k >= MJF_WAVE) return 0;
    out = sinf(s->phi);
    s->phi = fmodf(s->phi + dphi_at(s, k + MJF_SPS), TWO_PI);
    if (k < ramp) out *= (1 - cosf(TWO_PI * k / (2 * ramp))) / 2;
    else if (k >= MJF_WAVE - ramp) out *= (1 - cosf(TWO_PI * (MJF_WAVE - 1 - k) / (2 * ramp))) / 2;
    s->k = k + 1;
    return out;
}

void mjf_synth(const uint8_t tones[MJF_NN], float f0, float *out)
{
    mjf_gen g;
    int i;
    mjf_gen_start(&g, tones, f0);
    for (i = 0; i < MJF_WAVE; i++) out[i] = mjf_gen_next(&g);
}

/* ---- receiving ---- */
#define MAX_CAND 16                  /* 4 seats at most at once (and a text); 40 took 287 ms in the IC-705 emulator */
#define MIN_SCORE 10
#define LDPC_ITERS 25
struct mjf_rx { monitor_t mon; };

mjf_rx *mjf_rx_new(float f_min, float f_max)
{
    mjf_rx *r = (mjf_rx *)calloc(1, sizeof *r);
    monitor_config_t cfg;
    if (!r) return 0;
    cfg.f_min = f_min;
    cfg.f_max = f_max;
    cfg.sample_rate = MJF_RATE;
    cfg.time_osr = 2;      /* as the FT8 module's FT4: with 1, signals half a symbol off the grid were lost */
    cfg.freq_osr = 2;
    cfg.protocol = FTX_PROTOCOL_FT4;
    monitor_init(&r->mon, &cfg);
    if (!r->mon.window || !r->mon.last_frame || !r->mon.fft_work || !r->mon.wf.mag) return 0;   /* no memory */
    return r;
}

int mjf_rx_frame(const mjf_rx *r) { return r->mon.block_size; }
/* another range of the same width (between slots): the waterfall keeps only the range's bins */
void mjf_rx_tune(mjf_rx *r, float f_min)
{
    int w = r->mon.max_bin - r->mon.min_bin;
    r->mon.min_bin = (int)(f_min * r->mon.symbol_period);
    r->mon.max_bin = r->mon.min_bin + w;
}
void mjf_rx_feed(mjf_rx *r, const float *frame) { monitor_process(&r->mon, frame); }
uint32_t mjf_rx_bytes(const mjf_rx *r)
{
    const ftx_waterfall_t *w = &r->mon.wf;
    return (uint32_t)(w->max_blocks * w->time_osr * w->freq_osr * w->num_bins) * (uint32_t)sizeof w->mag[0];
}

int mjf_rx_decode(mjf_rx *r, mjf_heard_fn fn, void *ctx)
{
    ftx_candidate_t cand[MAX_CAND];
    ftx_message_t seen[MAX_CAND];
    const ftx_waterfall_t *wf = &r->mon.wf;
    int n = ftx_find_candidates(wf, MAX_CAND, cand, MIN_SCORE), i, k, got = 0;
    for (i = 0; i < n; i++) {
        ftx_message_t fm;
        ftx_decode_status_t st;
        float hz, sec;
        if (!ftx_decode_candidate(wf, &cand[i], LDPC_ITERS, &fm, &st)) continue;
        for (k = 0; k < got && memcmp(seen[k].payload, fm.payload, sizeof fm.payload); k++) ;
        if (k < got) continue;   /* the same message from another candidate */
        seen[got++] = fm;
        hz = (r->mon.min_bin + cand[i].freq_offset + (float)cand[i].freq_sub / wf->freq_osr) / r->mon.symbol_period;
        sec = (cand[i].time_offset + (float)cand[i].time_sub / wf->time_osr) * r->mon.symbol_period;
        if (ftx_message_get_i3(&fm) == 0 && ftx_message_get_n3(&fm) == 5) {
            mjf_msg m;
            ftx_message_decode_telemetry(&fm, m.b);
            m.b[0] &= 0x7Fu;
            fn(ctx, 1, &m, 0, hz, sec);
        } else {
            char text[40];
            ftx_message_offsets_t off;   /* ft8_lib writes it; not used */
            if (ftx_message_decode(&fm, NULL, text, &off) != FTX_MESSAGE_RC_OK) continue;
            fn(ctx, 0, 0, text, hz, sec);
        }
        if (got == MAX_CAND) break;
    }
    monitor_reset(&r->mon);
    return got;
}
