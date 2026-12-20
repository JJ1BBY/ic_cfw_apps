/* SPDX-License-Identifier: MIT */
/* MSK144 reception for strong pings (msk.h). The same steps as
 * tools/meteor/mskdemod.py and msk144rx.py, written for the radio: the
 * baseband by mixing with 1500 Hz and a low-pass filter instead of the
 * analytic signal. */
#include <math.h>
#include <string.h>
#include "msk.h"

#define PI 3.14159265358979323846

static const uint8_t SYNC[8] = { 0, 1, 1, 1, 0, 0, 1, 0 };

/* ---- the ping detector ---- */
void msk_det_init(struct msk_det *d, float thr_db)
{
    memset(d, 0, sizeof *d);
    d->thr = powf(10.0f, thr_db / 10.0f);
    d->warm = 50;
}

int msk_det_sample(struct msk_det *d, float x, uint32_t *start_block, uint32_t *nblocks, float *peak_db)
{
    d->acc += x * x;
    if (++d->n < 120u)
        return 0;
    const float p = d->acc / 120.0f;
    d->acc = 0.0f;
    d->n = 0;
    const uint32_t b = d->blocks++;
    if (d->warm) {
        d->warm--;
        d->floor = d->floor == 0.0f ? p : d->floor + 0.1f * (p - d->floor);
        return 0;
    }
    if (!d->in && p > 100.0f * d->floor) {  /* silence, then the receiver's noise: start again */
        d->floor = p;
        d->warm = 20;
        d->over = 0;
        return 0;
    }
    d->floor += (p < d->floor ? 0.05f : 0.0005f) * (p - d->floor);
    const float ratio = p / (d->floor > 1e-12f ? d->floor : 1e-12f);
    if (!d->in) {
        if (ratio > d->thr) {
            if (++d->over >= 2u) {
                d->in = 1;
                d->start = b + 1u - d->over;
                d->under = 0;
                d->peak = ratio;
            }
        } else {
            d->over = 0;
        }
        return 0;
    }
    if (ratio > d->peak)
        d->peak = ratio;
    if (ratio < d->thr * 0.63f)             /* 2 dB under */
        d->under++;
    else
        d->under = 0;
    const uint32_t len = b + 1u - d->start;
    if (d->under >= 3u || len >= MSK_MAX_SEG / 120u - 6u) {
        *start_block = d->start;
        *nblocks = len - (d->under >= 3u ? d->under : 0u);
        *peak_db = 10.0f * log10f(d->peak);
        d->in = 0;
        d->over = 0;
        d->under = 0;
        return 1;
    }
    return 0;
}

/* ---- CRC-13 ---- */
uint32_t msk_crc13(const uint8_t *m)
{
    uint32_t r = 0;
    for (uint32_t i = 0; i < 77u + 6u; i++) {
        const uint32_t bit = i < 77u ? m[i] : 0u;
        const uint32_t fb = ((r >> 12) & 1u) ^ bit;
        r = (r << 1) & 0x1FFFu;
        if (fb)
            r ^= 0x15D7u;
    }
    return r;
}

int msk_crc_ok(const uint8_t *cw)
{
    uint32_t c = 0;
    for (uint32_t i = 77; i < 90; i++)
        c = (c << 1) | cw[i];
    return msk_crc13(cw) == c;
}

/* ---- decoding ---- */
#define TAPS 33

/* |sum z[k] e^(-j 2 pi f k / rate)| over k (a phasor turned by multiplication) */
static float line(const float *zr, const float *zi, uint32_t n, float f, float rate)
{
    const double w = -2.0 * PI * f / rate;
    const float cw = (float)cos(w), sw = (float)sin(w);
    float c = 1.0f, s = 0.0f, ar = 0.0f, ai = 0.0f;
    for (uint32_t k = 0; k < n; k++) {
        ar += zr[k] * c - zi[k] * s;
        ai += zr[k] * s + zi[k] * c;
        const float t = c * cw - s * sw;
        s = c * sw + s * cw;
        c = t;
        if ((k & 1023u) == 1023u) {         /* keep the phasor on the unit circle */
            const float m = 1.5f - 0.5f * (c * c + s * s);
            c *= m;
            s *= m;
        }
    }
    return sqrtf(ar * ar + ai * ai);
}

static float pair(const float *zr, const float *zi, uint32_t n, float d, float rate)
{
    const float a = line(zr, zi, n, 1000.0f + 2.0f * d, rate);
    const float b = line(zr, zi, n, -1000.0f + 2.0f * d, rate);
    return a < b ? a : b;
}

static int sync_err(const uint8_t *b)
{
    int e = 0;
    for (int i = 0; i < 8; i++)
        e += (b[i] != SYNC[i]) + (b[56 + i] != SYNC[i]);
    return e;
}

static int add(struct msk_result *out, uint32_t n, uint32_t max, const uint8_t *frame, float fc, uint32_t frames)
{
    uint8_t cw[128];
    memcpy(cw, frame + 8, 48);
    memcpy(cw + 48, frame + 64, 80);
    if (!msk_crc_ok(cw))
        return 0;
    for (uint32_t i = 0; i < n; i++)
        if (!memcmp(out[i].cw, cw, 90)) {   /* the same message (its parity may differ) */
            out[i].frames += frames;
            return 0;
        }
    if (n >= max)
        return 0;
    memcpy(out[n].cw, cw, 128);
    out[n].fc = fc;
    out[n].frames = frames;
    return 1;
}

uint32_t msk_decode(float *work, uint32_t n, struct msk_result *out, uint32_t max)
{
    if (n > MSK_MAX_SEG)
        n = MSK_MAX_SEG;
    if (n < 12u * MSK_SPS * 10u)            /* under 60 ms: not a frame */
        return 0;
    /* four buffers of MSK_MAX_SEG: X the samples, A and B the mixed signal,
     * then C and X the filtered baseband (I, Q); A and B again for the squared
     * signal, then the soft bits (A) and the hard bits (B, bytes) */
    float *X = work, *A = work + MSK_MAX_SEG, *B = work + 2 * MSK_MAX_SEG, *C = work + 3 * MSK_MAX_SEG;
    float *br = C, *bi = X, *zr = A, *zi = B, *soft = A;
    uint8_t *bits = (uint8_t *)B;
    /* the baseband: mix with 1500 Hz, low-pass (cut 1300 Hz, Hann-windowed sinc) */
    static float h[TAPS];
    static int h_ok;
    if (!h_ok) {
        float sum = 0.0f;
        for (int k = 0; k < TAPS; k++) {
            const double t = k - (TAPS - 1) / 2.0, fcut = 1300.0 / MSK_RATE;
            const double s = t == 0.0 ? 2.0 * fcut : sin(2.0 * PI * fcut * t) / (PI * t);
            h[k] = (float)(s * (0.5 - 0.5 * cos(2.0 * PI * k / (TAPS - 1))));
            sum += h[k];
        }
        for (int k = 0; k < TAPS; k++)
            h[k] /= sum;
        h_ok = 1;
    }
    {
        const double w = -2.0 * PI * 1500.0 / MSK_RATE;
        const float cw = (float)cos(w), sw = (float)sin(w);
        float c = 1.0f, s = 0.0f;
        for (uint32_t k = 0; k < n; k++) {
            A[k] = X[k] * c;
            B[k] = X[k] * s;
            const float t = c * cw - s * sw;
            s = c * sw + s * cw;
            c = t;
            if ((k & 1023u) == 1023u) {
                const float m = 1.5f - 0.5f * (c * c + s * s);
                c *= m;
                s *= m;
            }
        }
        for (uint32_t k = 0; k < n; k++) {
            float ar = 0.0f, ai = 0.0f;
            for (int j = 0; j < TAPS; j++) {
                const int32_t i = (int32_t)k + j - (TAPS - 1) / 2;
                if (i >= 0 && (uint32_t)i < n) {
                    ar += h[j] * A[i];
                    ai += h[j] * B[i];
                }
            }
            C[k] = ar;
            X[k] = ai;                      /* X[k] is not read again (the filter reads A and B) */
        }
    }
    /* squared, two samples summed (6 kHz): lines at +-1000 + 2 d Hz */
    const uint32_t m = n / 2u;
    for (uint32_t k = 0; k < m; k++) {
        const float r0 = br[2 * k], i0 = bi[2 * k], r1 = br[2 * k + 1], i1 = bi[2 * k + 1];
        zr[k] = r0 * r0 - i0 * i0 + r1 * r1 - i1 * i1;
        zi[k] = 2.0f * (r0 * i0 + r1 * i1);
    }
    float best = -1.0f, d = 0.0f;
    for (float t = -80.0f; t <= 80.0f; t += 1.0f) {
        const float v = pair(zr, zi, m, t, MSK_RATE / 2.0f);
        if (v > best) {
            best = v;
            d = t;
        }
    }
    const float d0 = d;
    for (float t = d0 - 1.5f; t <= d0 + 1.5f; t += 0.05f) {
        const float v = pair(zr, zi, m, t, MSK_RATE / 2.0f);
        if (v > best) {
            best = v;
            d = t;
        }
    }
    const float fc = 1500.0f + d;
    /* the residual offset out */
    {
        const double w = -2.0 * PI * d / MSK_RATE;
        const float cw = (float)cos(w), sw = (float)sin(w);
        float c = 1.0f, s = 0.0f;
        for (uint32_t k = 0; k < n; k++) {
            const float r = br[k] * c - bi[k] * s, i = br[k] * s + bi[k] * c;
            br[k] = r;
            bi[k] = i;
            const float t = c * cw - s * sw;
            s = c * sw + s * cw;
            c = t;
            if ((k & 1023u) == 1023u) {
                const float mm = 1.5f - 0.5f * (c * c + s * s);
                c *= mm;
                s *= mm;
            }
        }
    }
    /* the timing (whole samples) and the phase (2 degrees) */
    uint32_t tau = 0;
    float ph = 0.0f;
    best = -1.0f;
    for (uint32_t t = 0; t < 2u * MSK_SPS; t++) {
        const uint32_t nb = (n - t) / MSK_SPS - 1u;
        for (int a = 0; a < 90; a++) {
            const float p = (float)(a * PI / 90.0), c = cosf(p), s = sinf(p);
            float sum = 0.0f;
            for (uint32_t k = 0; k < nb; k++) {
                const float r = br[t + MSK_SPS * k], i = bi[t + MSK_SPS * k];
                /* (r + j i) e^(-j p): real = r c + i s, imag = i c - r s */
                sum += (k & 1u) ? fabsf(r * c + i * s) : fabsf(i * c - r * s);
            }
            if (sum > best) {
                best = sum;
                tau = t;
                ph = p;
            }
        }
    }
    const uint32_t nb = (n - tau) / MSK_SPS - 1u;
    {
        const float c = cosf(ph), s = sinf(ph);
        for (uint32_t k = 0; k < nb; k++) {
            const float r = br[tau + MSK_SPS * k], i = bi[tau + MSK_SPS * k];
            soft[k] = (k & 1u) ? r * c + i * s : i * c - r * s;
        }
    }
    /* the eight cases left (a shift of one bit, four sign patterns), both sync words, the CRC */
    static const int8_t sgn[4][2] = { { 1, 1 }, { -1, -1 }, { 1, -1 }, { -1, 1 } };
    uint32_t found = 0;
    for (uint32_t sh = 0; sh < 2u; sh++)
        for (uint32_t c = 0; c < 4u; c++) {
            const uint32_t len = nb - sh;
            for (uint32_t k = 0; k < len; k++) {
                const float v = soft[k + sh] * (float)sgn[c][k & 1u];
                bits[k] = v > 0.0f;
            }
            uint32_t got = 0;
            for (uint32_t q = 0; q + MSK_FRAME <= len; q++)
                if (sync_err(bits + q) <= 1) {
                    if (add(out, found, max, bits + q, fc, 1))
                        found++;
                    got++;
                }
            if (got)
                continue;
            /* none alone: the sum of the frames (the message repeats) */
            for (uint32_t q = 0; q < MSK_FRAME && q + 2u * MSK_FRAME <= len; q++) {
                if (sync_err(bits + q) > 2)
                    continue;
                uint8_t f[MSK_FRAME];
                const uint32_t kf = (len - q) / MSK_FRAME;
                for (uint32_t i = 0; i < MSK_FRAME; i++) {
                    float acc = 0.0f;
                    for (uint32_t j = 0; j < kf; j++)
                        acc += soft[q + j * MSK_FRAME + i + sh] * (float)sgn[c][(q + j * MSK_FRAME + i) & 1u];
                    f[i] = acc > 0.0f;
                }
                if (add(out, found, max, f, fc, 0))
                    found++;
            }
        }
    return found;
}
