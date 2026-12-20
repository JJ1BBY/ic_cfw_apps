/* FT8 signal-to-noise estimate in the usual 2500 Hz reference bandwidth,
 * MIT. Plain C on purpose: the PC test builds it
 * too (tests/test_ft8_snr.py).
 *   noise:  the median of every waterfall value of the slot (most cells hold
 *           only noise); for power in exponential (chi-square 2) noise the
 *           mean is the median / ln 2.
 *   signal: the mean power, over the 79 symbols, of the bin of the tone that
 *           was sent (the decoded message, encoded again).
 *   SNR = 10 log10(signal / noise - 1) + SNR_OFFSET, the offset turning "per
 *   waterfall bin" into "per 2500 Hz"; it was fitted on the PC with GFSK
 *   signals of known SNR at 8 start positions within a symbol (the error is
 *   within 1 dB; see the test). */
#include <stdint.h>
#include <math.h>
#include "ft8/decode.h"
#include "ft8/constants.h"
#include "ft8_snr.h"
#include "ic705.h"

/* power of a waterfall value (0.5 dB steps from -120 dB) */
static float power(uint8_t v)
{
    return powf(10.0f, ((float)v * 0.5f - 120.0f) * 0.1f);
}

static uint32_t *hist;                     /* 256 counts, from the heap */

int ft8_snr_init(void)
{
    if (!hist)
        hist = ic_alloc(256u * sizeof *hist);
    return hist != 0;
}

float ft8_noise_power(const ftx_waterfall_t *wf)
{
    if (!hist)
        return 1.0f;
    for (int i = 0; i < 256; i++)
        hist[i] = 0;
    uint32_t n = (uint32_t)wf->num_blocks * (uint32_t)wf->block_stride;
    for (uint32_t i = 0; i < n; i++)
        hist[wf->mag[i]]++;
    uint32_t half = n / 2u, sum = 0;
    int med = 0;
    for (; med < 255; med++) {
        sum += hist[med];
        if (sum >= half)
            break;
    }
    return power((uint8_t)med) / 0.6931472f;
}

int ft8_snr(const ftx_waterfall_t *wf, const ftx_candidate_t *c, const uint8_t *tones, float noise)
{
    int offset = c->time_offset;
    offset = offset * wf->time_osr + c->time_sub;
    offset = offset * wf->freq_osr + c->freq_sub;
    offset = offset * wf->num_bins + c->freq_offset;
    float sig = 0;
    int used = 0;
    int nn = wf->protocol == FTX_PROTOCOL_FT4 ? FT4_NN : FT8_NN;
    for (int k = 0; k < nn; k++) {
        int block = c->time_offset + k;
        if (block < 0 || block >= wf->num_blocks)
            continue;
        int bin = c->freq_offset + tones[k];
        if (bin < 0 || bin >= wf->num_bins)
            continue;
        sig += power(wf->mag[offset + k * wf->block_stride + tones[k]]);
        used++;
    }
    if (!used || noise <= 0)
        return -30;
    float ratio = sig / (float)used / noise - 1.0f;
    if (ratio < 0.001f)
        ratio = 0.001f;
    float snr = 10.0f * log10f(ratio) + (wf->protocol == FTX_PROTOCOL_FT4 ? SNR_OFFSET_FT4 : SNR_OFFSET);
    if (snr < -30.0f) snr = -30.0f;
    if (snr > 49.0f) snr = 49.0f;
    return (int)(snr < 0 ? snr - 0.5f : snr + 0.5f);
}
