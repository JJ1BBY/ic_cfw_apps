/* SPDX-License-Identifier: MIT */
/* APRS 1200 bit/s receiver: see aprs_rx.h. */
#include "aprs_rx.h"

/* 2047 cos / sin of 1200 Hz and 2200 Hz at 9.6 kHz, one period each
 * (8 and 48 samples): round(2047 * cos(2 pi f k / 9600)) */
static const int16_t m_cos[8] = {2047, 1447, 0, -1447, -2047, -1447, 0, 1447};
static const int16_t m_sin[8] = {0, 1447, 2047, 1447, 0, -1447, -2047, -1447};
static const int16_t s_cos[48] = {
    2047, 267, -1977, -783, 1773, 1246, -1447, -1624, 1024, 1891, -530, -2029, 0, 2029, 530, -1891,
    -1023, 1624, 1447, -1246, -1773, 783, 1977, -267, -2047, -267, 1977, 783, -1773, -1246, 1447, 1624,
    -1024, -1891, 530, 2029, 0, -2029, -530, 1891, 1023, -1624, -1447, 1246, 1773, -783, -1977, 267};
static const int16_t s_sin[48] = {
    0, 2029, 530, -1891, -1023, 1624, 1447, -1246, -1773, 783, 1977, -267, -2047, -267, 1977, 783,
    -1773, -1246, 1447, 1624, -1024, -1891, 530, 2029, 0, -2029, -530, 1891, 1024, -1624, -1447, 1246,
    1773, -783, -1977, 267, 2047, 267, -1977, -783, 1773, 1246, -1447, -1624, 1024, 1891, -530, -2029};

uint16_t aprs_fcs(const uint8_t *p, uint32_t n)
{
    uint32_t crc = 0xFFFF;
    for (uint32_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1;
    }
    return (uint16_t)(crc ^ 0xFFFF);
}

static uint8_t rev8(uint32_t v)
{
    uint32_t r = 0;
    for (int i = 0; i < 8; i++)
        r |= ((v >> i) & 1) << (7 - i);
    return (uint8_t)r;
}

static void hdlc_reset(struct aprs_hdlc *h)
{
    h->in_frame = 1;
    h->len = 0;
    h->cur = 0;
    h->curn = 0;
}

void aprs_rx_init(struct aprs_rx *rx)
{
    uint8_t *p = (uint8_t *)rx;
    for (uint32_t i = 0; i < sizeof *rx; i++)
        p[i] = 0;
}

uint32_t aprs_decim(struct aprs_rx *rx, const int16_t *in, uint32_t n, int16_t *out)
{
    uint32_t m = 0;
    for (uint32_t i = 0; i < n; i++) {
        rx->dec_sum += in[i];
        if (++rx->dec_n == APRS_DECIM) {
            out[m++] = (int16_t)(rx->dec_sum >> 3);      /* |sum| <= 5 * 32768: fits after >> 3 */
            rx->dec_sum = 0;
            rx->dec_n = 0;
        }
    }
    return m;
}

/* a closing flag: 1 = a good frame is in rx->f */
static int frame_end(struct aprs_rx *rx, struct aprs_hdlc *h, uint32_t branch)
{
    /* the flag's first 7 bits (0 and six 1s) went into the byte being collected:
     * the frame was whole octets if exactly those 7 are there */
    if (!h->in_frame || h->curn != 7 || h->len < APRS_MIN_FRAME)
        return 0;
    uint32_t n = h->len - 2u;
    uint16_t crc = aprs_fcs(h->buf, n);
    uint8_t order = 0;
    if (h->buf[n] == (crc & 0xFF) && h->buf[n + 1] == (crc >> 8))
        order = APRS_FCS_HDLC;
    else if (h->buf[n] == rev8(crc >> 8) && h->buf[n + 1] == rev8(crc & 0xFF))
        order = APRS_FCS_MSB;
    if (!order) {
        rx->bad_fcs++;
        return 0;
    }
    if (crc == rx->last_crc && n == rx->last_len && rx->k - rx->last_at < 4800u) {
        rx->dups++;                          /* the other branch had it already */
        return 0;
    }
    rx->last_crc = crc;
    rx->last_len = n;
    rx->last_at = rx->k;
    for (uint32_t i = 0; i < n; i++)
        rx->f.b[i] = h->buf[i];
    rx->f.len = (uint16_t)n;
    rx->f.fcs_order = order;
    rx->f.branch = (uint8_t)branch;
    rx->f.at = rx->k;
    rx->frames++;
    rx->by_branch[branch]++;
    if (order == APRS_FCS_HDLC)
        rx->fcs_hdlc++;
    else
        rx->fcs_msb++;
    return 1;
}

/* one bit after NRZI: 1 = a good frame is in rx->f */
static int hdlc_bit(struct aprs_rx *rx, struct aprs_hdlc *h, uint32_t b, uint32_t branch)
{
    int got = 0;
    rx->bits++;
    if (b) {
        if (++h->ones >= 7) {                /* abort, or no signal */
            h->in_frame = 0;
            rx->dcd = 0;
            return 0;
        }
    } else {
        if (h->ones == 6) {                  /* 0111111 then this 0: a flag */
            if (rx->bits - rx->flag_bit == 8u)
                rx->dcd = 1;
            rx->flag_bit = rx->bits;
            if (rx->dcd) {
                rx->dcd_at = rx->k;
                rx->dcd_seen = 1;
            }
            got = frame_end(rx, h, branch);
            hdlc_reset(h);
            h->ones = 0;
            return got;
        }
        if (h->ones == 5) {                  /* a zero put in by the sender */
            h->ones = 0;
            return 0;
        }
        h->ones = 0;
    }
    if (!h->in_frame)
        return 0;
    h->cur |= b << h->curn;
    if (++h->curn == 8) {
        if (h->len >= APRS_MAX_FRAME) {
            h->in_frame = 0;
            return 0;
        }
        h->buf[h->len++] = (uint8_t)h->cur;
        h->cur = 0;
        h->curn = 0;
    }
    return 0;
}

int aprs_rx_busy(const struct aprs_rx *rx)
{
    return rx->dcd || (rx->dcd_seen && rx->k - rx->dcd_at < 2880u);   /* 0.3 s */
}

int aprs_rx_sample(struct aprs_rx *rx, int32_t x)
{
    uint32_t i = rx->k % APRS_SPB;
    uint32_t j = rx->k % 48u;
    int32_t a;
    /* the sums over the last bit: take out the oldest product, put in the new one */
    a = x * m_cos[i]; rx->sm_i += a - rx->pm_i[i]; rx->pm_i[i] = a;
    a = x * m_sin[i]; rx->sm_q += a - rx->pm_q[i]; rx->pm_q[i] = a;
    a = x * s_cos[j]; rx->ss_i += a - rx->ps_i[i]; rx->ps_i[i] = a;
    a = x * s_sin[j]; rx->ss_q += a - rx->ps_q[i]; rx->ps_q[i] = a;
    rx->k++;
    int64_t em = (int64_t)rx->sm_i * rx->sm_i + (int64_t)rx->sm_q * rx->sm_q;
    int64_t es = (int64_t)rx->ss_i * rx->ss_i + (int64_t)rx->ss_q * rx->ss_q;
    int got = 0;
    for (uint32_t n = 0; n < APRS_BRANCHES; n++) {
        struct aprs_branch *br = &rx->br[n];
        int32_t d = em > es ? 1 : -1;                       /* 1 = mark (1200 Hz) */
        int32_t ph = (int32_t)br->phase;
        if (d != br->last_d) {
            /* a change of tone should come half a bit from the sampling point */
            ph -= (ph - 128) / 4;
            br->last_d = d;
        }
        ph += 256 / APRS_SPB;
        if (ph >= 256) {
            ph -= 256;
            uint32_t tone = d > 0;
            uint32_t bit = tone == br->h.last_tone;          /* NRZI: no change = 1 */
            br->h.last_tone = tone;
            if (hdlc_bit(rx, &br->h, bit, n))
                got = 1;
        }
        br->phase = (uint32_t)ph;
    }
    return got;
}
