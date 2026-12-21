/* Example: part B of part-demo (MIT): the module's variable, read after part A's stop changed it;
 * the module's library (AFSK) and its variable at the top of heap_a. */
#include <stdint.h>
#include "demo.h"
#include "ic705_afsk.h"

uint32_t pb_value(void)
{
    return 222u + demo_counter;
}

uint32_t pb_fcs(void)
{
    static const uint8_t abc[3] = {'A', 'B', 'C'};
    uint32_t f = aprs_fcs(abc, 3u);
    demo_far[3] = f;
    return f;
}
