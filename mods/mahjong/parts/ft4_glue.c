/* SPDX-License-Identifier: MIT */
/* The FT4 part's malloc for ft8_lib's receiver (monitor): each request a block of its own from
 * ic_alloc (the free memory is in two pieces, cached and uncached: one block of 46 KB did not fit,
 * 2026-12-21), recorded in the module (mj_ft4_blk, kept while the module runs); when the part is read
 * again, the recorded blocks are handed out again in the same order (the receiver asks the same
 * sizes), so taking the part out and in again takes no more memory. Nothing is freed on its own.
 * No <string.h>: it declares _impure_ptr, set below. */
#include <stddef.h>
#include <stdint.h>

#define NBLK 8
extern void *mj_ft4_blk[NBLK];      /* the module's records (ui_ft4.c) */
extern uint32_t mj_ft4_blksz[NBLK];
extern void *ic_alloc(uint32_t bytes);
extern void *ic_fw_alloc(uint32_t bytes);   /* permission heap.firmware: the radio's own heap */
static uint8_t taken[NBLK];

void ft4_mem_reset(void)
{
    int i;
    for (i = 0; i < NBLK; i++) taken[i] = 0;
}

void *malloc(size_t n)
{
    int i;
    for (i = 0; i < NBLK && mj_ft4_blk[i]; i++)
        if (!taken[i] && mj_ft4_blksz[i] >= n) { taken[i] = 1; return mj_ft4_blk[i]; }
    if (i == NBLK) return 0;
    /* the big one (the waterfall, 27 KB) from the radio's heap first: with the tiles loaded the
     * IC-705's own heaps have no room for it (2026-12-21, test_mahjong_ft4_rx); the rest ours first */
    if (n >= 16384u) mj_ft4_blk[i] = ic_fw_alloc((uint32_t)n);
    if (!mj_ft4_blk[i]) mj_ft4_blk[i] = ic_alloc((uint32_t)n);
    if (!mj_ft4_blk[i] && n < 16384u) mj_ft4_blk[i] = ic_fw_alloc((uint32_t)n);
    if (!mj_ft4_blk[i]) return 0;
    mj_ft4_blksz[i] = (uint32_t)n;
    taken[i] = 1;
    return mj_ft4_blk[i];
}

void *calloc(size_t n, size_t m)
{
    void *p = malloc(n * m);
    if (p) __builtin_memset(p, 0, n * m);
    return p;
}

void free(void *p) { (void)p; }

/* kiss_fft's error path (never taken with the sizes used here): log and stop, as the FT8 module */
extern void ic_log(const char *s);
extern void ic_sleep_ms(uint32_t ms);
void exit(int c) { (void)c; for (;;) ic_sleep_ms(1000); }
int fprintf(void *f, const char *fmt, ...) { (void)f; ic_log(fmt); return 0; }
static uint32_t impure_dummy[16];               /* fprintf(stderr, ...) reads stderr through _impure_ptr */
void *_impure_ptr = impure_dummy;
