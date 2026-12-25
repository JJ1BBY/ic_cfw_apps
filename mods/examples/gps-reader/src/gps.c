/* Example: the radio's GPS position through the SDK (MIT). */
#include <stdint.h>
#include "ic705.h"

struct ic_gps_fix last;               /* the latest reading (the emulator tests read it) */
uint32_t fixes, no_fixes;             /* readings with and without a fix */

void on_tick(void)
{
    if (ic_gps_fix(&last) == 1)       /* not "non-zero": -1 on a radio without a receiver */
        fixes++;
    else
        no_fixes++;
}
