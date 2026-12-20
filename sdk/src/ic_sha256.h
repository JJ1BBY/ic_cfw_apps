/* SDK internal: SHA-256 and HMAC-SHA256 (sha256.c), MIT. */
#ifndef IC_SHA256_H
#define IC_SHA256_H
#include <stdint.h>

struct ic_sha256 {
    uint32_t h[8];
    uint64_t len;
    uint32_t n;
    uint8_t buf[64];
};

struct ic_hmac {
    uint8_t key[64];
    struct ic_sha256 inner;
};

void ic_sha256_init(struct ic_sha256 *s);
void ic_sha256_update(struct ic_sha256 *s, const void *data, uint32_t len);
void ic_sha256_final(struct ic_sha256 *s, uint8_t out[32]);
void ic_hmac_init(struct ic_hmac *m, const uint8_t *key, uint32_t key_len);
void ic_hmac_final(struct ic_hmac *m, uint8_t out[32]);

#endif
