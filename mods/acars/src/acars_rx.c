/* SPDX-License-Identifier: MIT */
/* ACARS receiver: see acars_rx.h. How it works:
 *  1. 48 kHz -> 12 kHz: sums of 4 (acars_decim).
 *  2. A slow average is taken off (DC). The sample is multiplied by 1800 Hz
 *     (cos, -sin) and low-passed: the 2400 Hz tone is now turning forward at
 *     600 Hz, the 1200 Hz tone backward at 600 Hz, a quarter turn a bit.
 *  3. d = Im(z[now] * conj(z[one bit ago])): + for 2400 Hz, - for 1200 Hz,
 *     whatever the sign of the audio and the phase of the tones.
 *  4. Search: the signs d should have at the ends of the 48 known bits (the
 *     last 8 pre-key ones, + * SYN SYN SOH) against d: where that sum is a
 *     large part of the sum of |d| and is the largest of ACARS_SPB samples
 *     running, and at most 3 of the 48 signs are wrong, a frame starts.
 *  5. A bit every ACARS_SPB samples, at the end of the bit. "2400 Hz = the
 *     same bit as before, 1200 Hz = the other one" means: at the end of a
 *     bit the tone's phase is one of two values half a turn apart, and
 *     which one is the bit (2400 Hz adds a whole turn, 1200 Hz half a turn).
 *     So the bit is read from the phase itself: a = z turned back to the
 *     audio's own frequency (the analytic signal), compared with a
 *     reference r made from the 48 known bits and then following the
 *     decisions slowly. One wrong decision is one wrong bit (reading the
 *     tones instead would turn every later bit over). 8 bits a character,
 *     bit 0 first. The sample point moves by one sample when |d| is larger
 *     there for 32 bits; r is turned by what 1800 Hz turns in a sample.
 *  6. The frame ends with ETX or ETB, two BCS bytes and (expected) DEL. */
#include "acars_rx.h"

/* the known bits before the text, in the order sent: pre-key 1 x 8, then
 * '+' 0xAB, '*' 0x2A, SYN 0x16 twice, SOH 0x01 (with the odd parity bit), bit 0
 * first; as the tones: 1 = the same as the bit before (2400 Hz), 0 = not */
static const uint8_t known[6] = {0xFF, 0xAB, 0x2A, 0x16, 0x16, 0x01};
static uint8_t tone[ACARS_SYNC_BITS];       /* 1 = 2400 Hz; made once */
static uint32_t tone_made;

static void make_tone(void)
{
    uint32_t prev = 1;
    for (uint32_t i = 0; i < ACARS_SYNC_BITS; i++) {
        uint32_t b = (known[i / 8] >> (i % 8)) & 1u;
        tone[i] = (uint8_t)(b == prev);
        prev = b;
    }
    tone_made = 1;
}

void acars_rx_init(struct acars_rx *rx)
{
    uint8_t *p = (uint8_t *)rx;
    for (uint32_t i = 0; i < sizeof *rx; i++)
        p[i] = 0;
    if (!tone_made)
        make_tone();
}

uint32_t acars_decim(struct acars_rx *rx, const int16_t *in, uint32_t n, int16_t *out)
{
    uint32_t w = 0;
    int32_t sum = rx->dec_sum;
    uint32_t k = rx->dec_n;
    for (uint32_t i = 0; i < n; i++) {
        sum += in[i];
        if (++k == ACARS_DECIM) {
            out[w++] = (int16_t)(sum / ACARS_DECIM);
            sum = 0;
            k = 0;
        }
    }
    rx->dec_sum = sum;
    rx->dec_n = k;
    return w;
}

int acars_parity_ok(uint8_t c)
{
    c ^= (uint8_t)(c >> 4);
    c ^= (uint8_t)(c >> 2);
    c ^= (uint8_t)(c >> 1);
    return c & 1;
}

static inline int32_t dat(const struct acars_rx *rx, uint32_t back)
{
    return rx->d[(rx->n - 1u - back) & (ACARS_DHIST - 1u)];
}

static inline int64_t absl(int32_t v)
{
    return v < 0 ? -(int64_t)v : v;
}

/* the 48 known bits ending at the sample `back` samples ago: the sum with
 * the expected signs, the sum of |d|, and how many signs are wrong */
static void window(const struct acars_rx *rx, uint32_t back, int64_t *c, int64_t *a, uint32_t *wrong)
{
    int64_t cs = 0, as = 0;
    uint32_t w = 0;
    for (uint32_t k = 0; k < ACARS_SYNC_BITS; k++) {
        int32_t v = dat(rx, back + (ACARS_SYNC_BITS - 1u - k) * ACARS_SPB);
        as += absl(v);
        if (tone[k]) {
            cs += v;
            w += v <= 0;
        } else {
            cs -= v;
            w += v >= 0;
        }
    }
    *c = cs;
    *a = as;
    *wrong = w;
}

static void frame_begin(struct acars_rx *rx, uint32_t at, uint32_t wrong)
{
    /* the reference phase: the last 24 known bits' samples (SYN SYN SOH),
     * each with its bit's sign; the last ones, so that a slow turn of the
     * phase over the 48 bits (a clock or tone a little off) does not matter */
    int32_t ri = 0, rq = 0;
    for (uint32_t k = ACARS_SYNC_BITS - 24u; k < ACARS_SYNC_BITS; k++) {
        uint32_t i = (at - 1u - (ACARS_SYNC_BITS - 1u - k) * ACARS_SPB) & (ACARS_DHIST - 1u);
        if ((known[k / 8] >> (k % 8)) & 1u) {
            ri += rx->ai[i];
            rq += rx->aq[i];
        } else {
            ri -= rx->ai[i];
            rq -= rx->aq[i];
        }
    }
    rx->ri = ri / 24;
    rx->rq = rq / 24;
    rx->in_frame = 1;
    rx->next = at + ACARS_SPB;              /* the end of the first bit after SOH */
    rx->sh = 0;
    rx->nbits = 0;
    rx->tail = 0;
    rx->te = rx->tc = rx->tl = 0;
    rx->tn = 0;
    rx->f.len = 1;
    rx->f.raw[0] = ACARS_SOH;
    rx->f.parity_errors = 0;
    rx->f.del_ok = 0;
    rx->f.sync_errors = (uint8_t)wrong;
    rx->f.bcs[0] = rx->f.bcs[1] = 0;
    rx->syncs++;
}

/* a character is complete: 1 = the frame is complete too */
static int frame_byte(struct acars_rx *rx, uint8_t c)
{
    struct acars_frame *f = &rx->f;
    if (rx->tail) {                         /* 1, 2: the BCS bytes; 3: DEL */
        if (rx->tail <= 2) {
            f->bcs[rx->tail - 1] = c;
            rx->tail++;
            return 0;
        }
        f->del_ok = c == ACARS_DEL;
        rx->in_frame = 0;
        return 1;
    }
    f->raw[f->len++] = c;
    if (!acars_parity_ok(c) && f->parity_errors < 255)
        f->parity_errors++;
    if ((c & 0x7F) == ACARS_ETX || (c & 0x7F) == ACARS_ETB) {
        rx->tail = 1;
        return 0;
    }
    if (f->len == ACARS_MAX_RAW) {          /* no suffix came */
        rx->in_frame = 0;
        rx->dropped++;
    }
    return 0;
}

int acars_rx_sample(struct acars_rx *rx, int32_t x)
{
    /* DC out: a one-pole average over about 128 samples */
    int32_t y = x - (rx->dc >> 7);
    rx->dc += y;
    if (y > 32767)
        y = 32767;
    else if (y < -32768)
        y = -32768;
    /* to 0 Hz */
    int32_t mi = (y * acars_cos[rx->nco]) >> 14;
    int32_t mq = -(y * acars_sin[rx->nco]) >> 14;
    rx->hi[rx->hpos] = rx->hi[rx->hpos + ACARS_LP_TAPS] = (int16_t)(mi > 32767 ? 32767 : mi < -32768 ? -32768 : mi);
    rx->hq[rx->hpos] = rx->hq[rx->hpos + ACARS_LP_TAPS] = (int16_t)(mq > 32767 ? 32767 : mq < -32768 ? -32768 : mq);
    if (++rx->hpos == ACARS_LP_TAPS)
        rx->hpos = 0;
    const int16_t *pi = rx->hi + rx->hpos, *pq = rx->hq + rx->hpos;
    int32_t fi = 0, fq = 0;
    for (uint32_t k = 0; k < ACARS_LP_TAPS; k++) {
        fi += pi[k] * acars_lp[k];
        fq += pq[k] * acars_lp[k];
    }
    int32_t zi = fi >> 16, zq = fq >> 16;   /* 15 bits */
    int32_t oi = rx->zi[rx->zpos], oq = rx->zq[rx->zpos];
    rx->zi[rx->zpos] = zi;
    rx->zq[rx->zpos] = zq;
    if (++rx->zpos == ACARS_SPB)
        rx->zpos = 0;
    rx->d[rx->n & (ACARS_DHIST - 1u)] = zq * oi - zi * oq;
    /* back to the audio's frequency: z * (cos + j sin) of the same 1800 Hz */
    rx->ai[rx->n & (ACARS_DHIST - 1u)] = (int16_t)((zi * acars_cos[rx->nco] - zq * acars_sin[rx->nco]) >> 14);
    rx->aq[rx->n & (ACARS_DHIST - 1u)] = (int16_t)((zi * acars_sin[rx->nco] + zq * acars_cos[rx->nco]) >> 14);
    rx->n++;
    if (++rx->nco == ACARS_NCO_N)
        rx->nco = 0;

    if (!rx->in_frame) {
        int64_t c, a;
        uint32_t wrong;
        if (rx->n < ACARS_DHIST)
            return 0;
        window(rx, 0, &c, &a, &wrong);
        /* a candidate: the sum is more than half of what a clean signal
         * gives, and the signal is not just rounding (|d| 8 a bit) */
        int good = c > 0 && 2 * c >= a && a >= 8 * ACARS_SYNC_BITS;
        if (!rx->cand) {
            if (!good)
                return 0;
            rx->cand = ACARS_SPB;
            rx->cand_c = c;
            rx->cand_n = rx->n;
        } else if (good && c > rx->cand_c) {
            rx->cand_c = c;
            rx->cand_n = rx->n;
        }
        if (--rx->cand)
            return 0;
        /* the best of ACARS_SPB samples running: the known bits must be there */
        window(rx, rx->n - rx->cand_n, &c, &a, &wrong);
        if (wrong <= 3)
            frame_begin(rx, rx->cand_n, wrong);
        return 0;
    }

    /* timing: one sample after a decision, |d| before, at and after it */
    if (rx->n == rx->next - ACARS_SPB + 1u && rx->f.len + rx->nbits > 1u) {
        rx->te += absl(dat(rx, 2));
        rx->tc += absl(dat(rx, 1));
        rx->tl += absl(dat(rx, 0));
        if (++rx->tn == 32) {
            int64_t m = rx->tc + (rx->tc >> 4);
            /* a sample earlier or later: 1800 Hz is acars_cos[1], acars_sin[1] of a turn away */
            int32_t ri = rx->ri, rq = rx->rq;
            if (rx->te > m && rx->te >= rx->tl) {
                rx->next--;
                rx->ri = (ri * acars_cos[1] + rq * acars_sin[1]) >> 14;
                rx->rq = (rq * acars_cos[1] - ri * acars_sin[1]) >> 14;
            } else if (rx->tl > m && rx->tl > rx->te) {
                rx->next++;
                rx->ri = (ri * acars_cos[1] - rq * acars_sin[1]) >> 14;
                rx->rq = (rq * acars_cos[1] + ri * acars_sin[1]) >> 14;
            }
            rx->te = rx->tc = rx->tl = 0;
            rx->tn = 0;
        }
    }
    if (rx->n != rx->next)
        return 0;
    rx->next += ACARS_SPB;
    int32_t ai = rx->ai[(rx->n - 1u) & (ACARS_DHIST - 1u)], aq = rx->aq[(rx->n - 1u) & (ACARS_DHIST - 1u)];
    uint32_t bit = ai * rx->ri + aq * rx->rq > 0;
    /* r follows the decisions: an eighth of the way to this sample */
    rx->ri += ((bit ? ai : -ai) - rx->ri) / 8;
    rx->rq += ((bit ? aq : -aq) - rx->rq) / 8;
    rx->sh |= bit << rx->nbits;
    if (++rx->nbits < 8)
        return 0;
    uint8_t ch = (uint8_t)rx->sh;
    rx->sh = 0;
    rx->nbits = 0;
    return frame_byte(rx, ch);
}
