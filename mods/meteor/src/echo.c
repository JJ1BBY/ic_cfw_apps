/* SPDX-License-Identifier: MIT */
/* METEOR: the echo counter (echo.h). */
#include <math.h>
#include "echo.h"

static const float offs[ECHO_BINS] = { -50.0f, 0.0f, 50.0f, -300.0f, 300.0f };

void echo_init(struct echo_det *d, float rate, float tone, float thr_db)
{
    echo_init_kind(d, ECHO_TONE, rate, tone, thr_db);
}

void echo_init_kind(struct echo_det *d, uint32_t kind, float rate, float tone, float thr_db)
{
    d->kind = kind;
    d->wide = 0.0f;
    for (int k = 0; k < ECHO_BINS; k++) {
        const double w = 2.0 * 3.14159265358979323846 * (tone + offs[k]) / rate;
        d->wc[k] = (float)cos(w);
        d->ws[k] = (float)sin(w);
        d->c[k] = 1.0f;
        d->s[k] = 0.0f;
        d->i[k] = d->q[k] = 0.0f;
    }
    d->block_len = (uint32_t)(rate / 100.0f + 0.5f);   /* 10 ms */
    d->win_step = (float)(2.0 * 3.14159265358979323846 / d->block_len);
    d->wsum2 = 0.25f * (float)d->block_len * (float)d->block_len;   /* (N / 2)^2 */
    d->ms_block = 10;
    d->n = 0;
    d->blocks = 0;
    d->noise = 0.0f;
    d->warm = 50;                                      /* 0.5 s */
    d->thr_db = thr_db;
    d->snr_db = 0.0f;
    d->over = d->under = d->in = 0;
    d->peak = 0.0f;
}

static int block_end(struct echo_det *d, struct echo_event *ev)
{
    float p[ECHO_BINS];
    const float nn = d->wsum2;
    for (int k = 0; k < ECHO_BINS; k++) {
        p[k] = (d->i[k] * d->i[k] + d->q[k] * d->q[k]) / nn;
        d->i[k] = d->q[k] = 0.0f;
        /* keep the phasors on the unit circle */
        const float m = 1.5f - 0.5f * (d->c[k] * d->c[k] + d->s[k] * d->s[k]);
        d->c[k] *= m;
        d->s[k] *= m;
    }
    float sig = p[0] > p[1] ? p[0] : p[1];
    sig = sig > p[2] ? sig : p[2];
    float nz = 0.5f * (p[3] + p[4]);
    if (d->kind == ECHO_WIDE) {
        sig = d->wide / (float)d->block_len;
        nz = sig;
    }
    d->wide = 0.0f;
    const uint32_t b = d->blocks++;
    if (d->warm) {
        d->warm--;
        d->noise = d->noise == 0.0f ? nz : d->noise + 0.1f * (nz - d->noise);
        return 0;
    }
    if (d->kind == ECHO_WIDE && nz > 100.0f * d->noise && !d->in) {
        /* the receiver was silent and its noise came (20 dB and more): start again */
        d->noise = nz;
        d->warm = 20;
        d->over = 0;
        return 0;
    }
    if (d->kind == ECHO_WIDE) {
        /* the floor: down quickly, up slowly (a ping does not lift it much) */
        d->noise += (nz < d->noise ? 0.05f : nz > 4.0f * d->noise && !d->in ? 0.02f : 0.0005f) * (nz - d->noise);
    } else {
        /* the noise: a slow average; quick when the noise bins jump (by 6 dB) */
        d->noise += (nz > 4.0f * d->noise ? 0.2f : d->in ? 0.002f : 0.005f) * (nz - d->noise);
    }
    const float ref = d->noise > 1e-12f ? d->noise : 1e-12f;
    d->snr_db = 10.0f * log10f((sig > 1e-12f ? sig : 1e-12f) / ref);
    if (!d->in) {
        if (d->snr_db > d->thr_db) {
            if (++d->over >= ECHO_START) {
                d->in = 1;
                d->start = b + 1u - d->over;
                d->peak = d->snr_db;
                d->under = 0;
            }
        } else {
            d->over = 0;
        }
        return 0;
    }
    if (d->snr_db > d->peak)
        d->peak = d->snr_db;
    const uint32_t len_ms = (b + 1u - d->start) * d->ms_block;
    if (d->snr_db < d->thr_db - (float)ECHO_HYST)
        d->under++;
    else
        d->under = 0;
    if (d->under >= ECHO_END || len_ms >= ECHO_MAX_MS) {
        ev->start_block = d->start;
        ev->ms = len_ms - (d->under >= ECHO_END ? d->under * d->ms_block : 0u);
        ev->peak_db = d->peak;
        d->in = 0;
        d->over = 0;
        d->under = 0;
        return 1;
    }
    return 0;
}

int echo_sample(struct echo_det *d, float x, struct echo_event *ev)
{
    if (d->kind == ECHO_WIDE) {
        d->wide += x * x;
        if (++d->n < d->block_len)
            return 0;
        d->n = 0;
        return block_end(d, ev);
    }
    x *= 0.5f - 0.5f * cosf(d->win_step * (float)d->n);    /* Hann */
    for (int k = 0; k < ECHO_BINS; k++) {
        d->i[k] += x * d->c[k];
        d->q[k] += x * d->s[k];
        const float c = d->c[k] * d->wc[k] - d->s[k] * d->ws[k];
        d->s[k] = d->c[k] * d->ws[k] + d->s[k] * d->wc[k];
        d->c[k] = c;
    }
    if (++d->n < d->block_len)
        return 0;
    d->n = 0;
    return block_end(d, ev);
}
