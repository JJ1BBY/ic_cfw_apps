/* Example: grab the keys after MULTI is pressed, until EXIT (MIT). */
#include <stdint.h>
#include "ic705.h"

static uint32_t prev;

uint32_t on_key(uint32_t k)
{
    uint32_t edge = k && k != prev;
    prev = k;
    if (!ic_input_grabbed()) {
        if (edge && k == IC_KEY_MULTI) {
            ic_input_grab(1);
            ic_log("grab.on");
            return 0;
        }
        return k;                       /* not grabbed: the firmware gets it anyway */
    }
    if (edge) {
        ic_log_u32("grab.key", k);
        if (k == IC_KEY_EXIT) {
            ic_input_grab(0);
            ic_log("grab.off");
        }
    }
    return 0;                           /* grabbed: the firmware sees no key */
}

static uint32_t touching;

void on_touch(void)
{
    uint32_t x, y;
    int t = ic_touch(&x, &y);
    if (t && !touching && ic_input_grabbed()) {
        ic_log_u32("grab.touch_x", x);
        ic_log_u32("grab.touch_y", y);
    }
    touching = (uint32_t)t;
}
