/* Example: part A of part-demo (MIT): a constant, a call into the module, the SDK's log. */
#include <stdint.h>
#include "ic705.h"
#include "demo.h"

extern volatile uint32_t pd_stops;
static uint32_t calls;                     /* the part's own zeroed variable */

uint32_t pa_value(void)
{
    calls++;
    return 111u + demo_counter;
}

uint32_t pa_call(uint32_t x)
{
    calls++;
    ic_log_u32("pd.part_a_calls", calls);
    return demo_twice(x) + 1u;
}

void pa_stop(void)
{
    pd_stops++;
    demo_counter += 100u;
}
