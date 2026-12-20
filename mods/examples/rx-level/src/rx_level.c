/* Example: peak level and sample count of the receive audio (MIT). */
#include <stdint.h>
#include "ic705.h"

static volatile uint32_t samples;      /* written in the interrupt */
static volatile int32_t peak;
static uint32_t ticks;

void on_audio(const int16_t *s)
{
    int32_t p = peak;
    for (int i = 0; i < IC_AUDIO_RX_BLOCK; i++) {
        int32_t v = s[i] < 0 ? -s[i] : s[i];
        if (v > p)
            p = v;
    }
    peak = p;
    samples += IC_AUDIO_RX_BLOCK;
}

void on_tick(void)
{
    if (++ticks < IC_CFG_EVERY)
        return;
    ticks = 0;
    ic_log_u32("rx.samples", samples);
    ic_log_u32("rx.peak", (uint32_t)peak);
    peak = 0;
}
