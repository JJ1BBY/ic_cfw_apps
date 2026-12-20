/* SPDX-License-Identifier: MIT */
/* SHA-256 (FIPS 180-4), ChaCha20 block (RFC 8439) and the wall shuffle. */
#include <string.h>
#include "mj.h"

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static void sha_block(uint32_t h[8], const uint8_t *p)
{
    uint32_t w[64], a, b, c, d, e, f, g, hh, t1, t2;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; hh = h[7];
    for (i = 0; i < 64; i++) {
        t1 = hh + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void mj_sha256(const uint8_t *msg, uint32_t len, uint8_t out[32])
{
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t buf[64];
    uint32_t i, n = len;
    while (n >= 64) { sha_block(h, msg); msg += 64; n -= 64; }
    memset(buf, 0, 64);
    memcpy(buf, msg, n);
    buf[n] = 0x80;
    if (n >= 56) { sha_block(h, buf); memset(buf, 0, 64); }
    /* bit length (messages here are far below 2^29 bytes) */
    buf[59] = (uint8_t)(len >> 29);
    buf[60] = (uint8_t)(len >> 21); buf[61] = (uint8_t)(len >> 13);
    buf[62] = (uint8_t)(len >> 5); buf[63] = (uint8_t)(len << 3);
    sha_block(h, buf);
    for (i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(h[i] >> 24); out[4 * i + 1] = (uint8_t)(h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(h[i] >> 8); out[4 * i + 3] = (uint8_t)h[i];
    }
}

static uint32_t le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

#define QR(a, b, c, d) a += b; d ^= a; d = ROL(d, 16); c += d; b ^= c; b = ROL(b, 12); \
                       a += b; d ^= a; d = ROL(d, 8);  c += d; b ^= c; b = ROL(b, 7)

void mj_chacha20_block(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t out[64])
{
    uint32_t s[16], x[16];
    int i;
    s[0] = 0x61707865; s[1] = 0x3320646e; s[2] = 0x79622d32; s[3] = 0x6b206574;
    for (i = 0; i < 8; i++) s[4 + i] = le32(key + 4 * i);
    s[12] = counter;
    for (i = 0; i < 3; i++) s[13 + i] = le32(nonce + 4 * i);
    memcpy(x, s, sizeof x);
    for (i = 0; i < 10; i++) {
        QR(x[0], x[4], x[8], x[12]); QR(x[1], x[5], x[9], x[13]);
        QR(x[2], x[6], x[10], x[14]); QR(x[3], x[7], x[11], x[15]);
        QR(x[0], x[5], x[10], x[15]); QR(x[1], x[6], x[11], x[12]);
        QR(x[2], x[7], x[8], x[13]); QR(x[3], x[4], x[9], x[14]);
    }
    for (i = 0; i < 16; i++) {
        uint32_t v = x[i] + s[i];
        out[4 * i] = (uint8_t)v; out[4 * i + 1] = (uint8_t)(v >> 8);
        out[4 * i + 2] = (uint8_t)(v >> 16); out[4 * i + 3] = (uint8_t)(v >> 24);
    }
}

typedef struct { uint8_t key[32], nonce[12], buf[64]; uint32_t ctr; uint8_t pos; } stream;

static uint32_t next32(stream *s)
{
    uint32_t v;
    if (s->pos >= 64) { mj_chacha20_block(s->key, s->ctr++, s->nonce, s->buf); s->pos = 0; }
    v = le32(s->buf + s->pos);
    s->pos += 4;
    return v;
}

/* uniform in 0..n-1 (n <= 136): take the low bits of a word under the next power of two,
 * draw again when the value is n or more. No division. */
static uint32_t uniform(stream *s, uint32_t n)
{
    uint32_t mask = 1, r;
    while (mask < n - 1) mask = mask << 1 | 1;
    do r = next32(s) & mask; while (r >= n);
    return r;
}

void mj_wall_make(const uint32_t seeds[4], uint32_t hand_no, uint8_t wall[MJ_NTILE])
{
    stream s;
    uint8_t in[16];
    int i;
    for (i = 0; i < 4; i++) {
        in[4 * i] = (uint8_t)seeds[i]; in[4 * i + 1] = (uint8_t)(seeds[i] >> 8);
        in[4 * i + 2] = (uint8_t)(seeds[i] >> 16); in[4 * i + 3] = (uint8_t)(seeds[i] >> 24);
    }
    mj_sha256(in, 16, s.key);
    memset(s.nonce, 0, 12);
    s.nonce[0] = (uint8_t)hand_no; s.nonce[1] = (uint8_t)(hand_no >> 8);
    s.nonce[2] = (uint8_t)(hand_no >> 16); s.nonce[3] = (uint8_t)(hand_no >> 24);
    s.ctr = 0;
    s.pos = 64;
    for (i = 0; i < MJ_NTILE; i++) wall[i] = (uint8_t)i;
    for (i = MJ_NTILE - 1; i > 0; i--) {
        uint32_t j = uniform(&s, (uint32_t)i + 1);
        uint8_t t = wall[i]; wall[i] = wall[j]; wall[j] = t;
    }
}
