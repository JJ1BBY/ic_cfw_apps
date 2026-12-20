/* Example: the radio's own font from a module without a [launcher] entry (MIT).
 * One second after start, a black band at the bottom with three lines of text;
 * `tb_pending` follows ic_text_pending() (the tests read it). */
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"

volatile uint32_t tb_ticks, tb_queued, tb_pending = 0xFFFFFFFFu, tb_drawn_at;

void on_tick(void)
{
    tb_ticks++;
    if (tb_ticks == 100u && ic_overlay_open(180, 92)) {
        ic_gfx_fill(0, 0, 480, 92, IC_COL_BG);
        ic_gfx_fill(0, 0, 480, 1, IC_COL_FRAME);
        tb_queued = (uint32_t)(ic_text(8, 6, "TEXT BAND", 18, IC_COL_TEXT, IC_TEXT_LEFT)
                 + ic_text(8, 34, "no launcher entry", 14, IC_COL_TEXT_SUB, IC_TEXT_LEFT)
                 + ic_text(472, 60, "14.074.00", 24, IC_COL_SELECT, IC_TEXT_RIGHT | IC_TEXT_DIGITS));
        ic_overlay_show(1);
        ic_log_u32("textband.queued", tb_queued);
    }
    if (tb_ticks > 100u) {
        uint32_t p = (uint32_t)ic_text_pending();
        if (p == 0 && tb_pending != 0)
            tb_drawn_at = tb_ticks;
        tb_pending = p;
    }
}
