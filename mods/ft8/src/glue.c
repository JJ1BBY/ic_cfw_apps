/* C library pieces ft8_lib needs, on top of the SDK (MIT). */
#include <stddef.h>
#include <stdint.h>
#include "ic705.h"
#include "ft8_shared.h"

/* The firmware's heap gives memory but never takes it back. To set the
 * monitor up again for another mode, the blocks of the first set-up (FT8, the
 * larger) are recorded and handed out again: each request takes the first
 * unused recorded block that is large enough. */
/* The DV picture buffer (ic_borrow_picture) for one block that fits neither
 * the firmware heap's cap nor ours (the waterfall with time_osr 2): the
 * radio's picture threads are held back while it is lent (on_picture_guard),
 * and a marker at its end shows whether anything else wrote there. */
static uint8_t *picture;
static uint32_t picture_size, picture_used;
static const uint32_t MARK[2] = { 0x38544642u, 0x574F5252u };   /* "BFT8RROW" */

uint32_t on_picture_guard(void)
{
    static uint32_t logged;
    if (!picture_used || !ft8_ui_launched())      /* held back only while FT8 runs */
        return 0;
    if (!logged) {
        logged = 1;
        ic_log("ft8.picture_held");               /* the radio wanted its picture buffer */
    }
    return 1;
}

static void mark(void)
{
    uint32_t *m = (uint32_t *)(picture + picture_size - sizeof MARK);
    m[0] = MARK[0];
    m[1] = MARK[1];
}

/* the worker, when FT8 starts: the radio may have used the buffer meanwhile
 * (the waterfall is made again every slot); from now on it is held back */
void ft8_borrow_start(void)
{
    if (picture_used)
        mark();
}

/* the worker, before trusting a slot: 1 = the lent buffer is untouched (or
 * not lent); 0 = something wrote into it (the marker is put back) */
int ft8_borrow_intact(void)
{
    if (!picture_used)
        return 1;
    const uint32_t *m = (const uint32_t *)(picture + picture_size - sizeof MARK);
    if (m[0] == MARK[0] && m[1] == MARK[1])
        return 1;
    mark();
    return 0;
}

#define NREC 16
static struct { void *p; size_t n; int used; } rec[NREC];
static int nrec, recording, reusing;

void ft8_alloc_record(int on)
{
    recording = on;
    if (on)
        nrec = 0;
}

void ft8_alloc_reuse(void)
{
    for (int i = 0; i < nrec; i++)
        rec[i].used = 0;
    reusing = 1;
}

void *malloc(size_t n)
{
    if (reusing) {
        for (int i = 0; i < nrec; i++)
            if (!rec[i].used && rec[i].n >= n) {
                rec[i].used = 1;
                for (size_t k = 0; k < rec[i].n; k++)
                    ((uint8_t *)rec[i].p)[k] = 0;
                return rec[i].p;
            }
        ic_log_u32("ft8.reuse_failed", n);
        return 0;
    }
    /* the large blocks (the waterfall, the FFT work) are data the monitor
     * fills again every slot: they may come from the firmware's own heap
     * (borrowed within its cap and reserve); otherwise from ours */
    void *p = 0;
    if (n >= 16384u) {
        p = ic_fw_alloc(n);
        if (p)
            ic_log_u32("ft8.fw_alloc", n);
    }
    if (!p)
        p = ic_alloc(n);
    if (!p && n >= 16384u && !picture_used && ic_has("borrow.picture")) {   /* the IC-705's alone */
        picture = ic_borrow_picture(&picture_size);
        if (picture && n + sizeof MARK <= picture_size) {
            picture_used = 1;
            p = picture;
            for (size_t k = 0; k < n; k++)
                ((uint8_t *)p)[k] = 0;
            mark();
            ic_log_u32("ft8.picture_lent", n);
        }
    }
    if (!p)
        ic_log_u32("ft8.alloc_failed", n);
    else if (recording && nrec < NREC) {
        rec[nrec].p = p;
        rec[nrec].n = n;
        nrec++;
    }
    return p;
}
void *calloc(size_t n, size_t m) { return malloc(n * m); }      /* ic_alloc zero-fills */
void free(void *p) { (void)p; }                                    /* nothing is freed */

/* the set-up of the monitor is over (ft8.c) */
void ft8_alloc_done(void)
{
    reusing = 0;
}
void exit(int c) { (void)c; for (;;) ic_sleep_ms(1000); }          /* kiss_fft's error path */
int fprintf(void *f, const char *fmt, ...) { (void)f; ic_log(fmt); return 0; }
int fputs(const char *s, void *f) { (void)f; ic_log(s); return 0; }
/* fprintf(stderr, ...) reads stderr through _impure_ptr: point it at zeros */
static uint32_t impure_dummy[16];               /* _stderr is the 4th word */
void *_impure_ptr = impure_dummy;
