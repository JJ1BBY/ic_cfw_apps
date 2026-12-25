/* Example: the radio's own font from a module without a [launcher] entry (MIT).
 * One second after start, a black band at the bottom with three lines of text;
 * `tb_pending` follows ic_text_pending() (the tests read it). */
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"

/* The band is the screen's rows TOP.. of a layer of the whole screen: on a card's build the resident part has
 * the layer open already, all of it, and ic_overlay_open answers 0 to another size. What is not drawn is clear. */
#define TOP 180u
#define ROWS (IC_SCREEN_H - TOP)

volatile uint32_t tb_ticks, tb_queued, tb_pending = 0xFFFFFFFFu, tb_drawn_at;

void on_tick(void)
{
    tb_ticks++;
    if (tb_ticks == 100u && ic_overlay_open(0, IC_SCREEN_H)) {
        ic_gfx_fill(0, TOP, IC_SCREEN_W, ROWS, IC_COL_BG);
        ic_gfx_fill(0, TOP, IC_SCREEN_W, 1, IC_COL_FRAME);
        tb_queued = (uint32_t)(ic_text(8, TOP + 6, "TEXT BAND", 18, IC_COL_TEXT, IC_TEXT_LEFT)
                 + ic_text(8, TOP + 34, "no launcher entry", 14, IC_COL_TEXT_SUB, IC_TEXT_LEFT)
                 + ic_text(472, TOP + 60, "14.074.00", 24, IC_COL_SELECT, IC_TEXT_RIGHT | IC_TEXT_DIGITS));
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
