/* Example: a low-priority worker thread (MIT). */
#include <stdint.h>
#include "ic705.h"

static volatile uint32_t loops;
static uint32_t started, ticks, id;

static void work(void *arg)
{
    (void)arg;
    for (;;) {
        loops++;
        if (!IC_CFG_BUSY)
            ic_sleep_ms(10);
    }
}

void on_tick(void)
{
    if (!started) {
        started = 1;
        id = ic_thread_start(work, 0, 2048);
        ic_log_u32("thread", id);
    }
    if (++ticks % 500 == 0)
        ic_log_u32("loops", loops);
}
