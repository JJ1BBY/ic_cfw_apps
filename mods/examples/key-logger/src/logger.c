/* Example module: logs key presses with ic_log (observe only). MIT. */
#include <stdint.h>
#include "ic705.h"

static uint32_t lines;

void on_tick(void)
{
    if (lines == 0) {
        ic_log("key-logger started");
        lines = 1;
    }
}

void on_key(uint32_t code)
{
    if (lines > IC_CFG_MAX_LINES)
        return;
    lines++;
    if (IC_CFG_WITH_TIME)
        ic_log_u32("tick", ic_tick_count());
    ic_log_u32("key", code);
}
