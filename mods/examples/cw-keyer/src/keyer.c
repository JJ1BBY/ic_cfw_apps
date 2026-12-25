/* Example: text sent by the radio's own CW keyer through the SDK's transmit request (MIT).
 * Built with the setting send = true only, choosing
 * CW KEYER in the launcher sends the setting text, once. With send = false (the default)
 * ic_tx_request is never called. The log has the keyer's speed and break-in, the answer
 * (a handle, or why it was refused) and how the sending ended.
 * Copy this too: before it asks to transmit, a module looks at where that would go out. In a split, a
 * duplex or a satellite mode it need not be the frequency heard. Not known (0), or in another band: not sent.
 * And this: nothing here is for a test. What the tests need more (another text, a stop, a time limit) they
 * ask from a module of their own, on the tests' side. */
#include <stdint.h>
#include "ic705.h"
#include "ic705_band.h"

static uint32_t asked;              /* chosen in the launcher: sent at the next ui.tick */
static int handle;                  /* the request being sent, 0 = none */

static int tx_elsewhere(void)
{
    const uint32_t t = ic_tx_frequency_hz();
    return !t || ic_band(t) != ic_band(ic_frequency_hz());
}

void on_launch(void)
{
    ic_log("cwk.launched");
    asked = 1;
}

void on_tick(void)
{
    if (!IC_CFG_SEND)
        return;
    if (asked) {
        asked = 0;
        ic_log_u32("cwk.wpm", ic_cw_wpm());
        ic_log_u32("cwk.breakin", (uint32_t)ic_cw_breakin());
        const struct ic_tx_req r = { IC_TX_CW, 0, 0, IC_TX_CW_MAX_MS, 0, IC_CFG_TEXT };
        const int h = tx_elsewhere() ? IC_TX_E_INHIBIT : ic_tx_request(&r);
        ic_log_u32("cwk.sent", (uint32_t)h);
        if (h > 0)
            handle = h;
    }
    if (handle) {
        const int st = ic_tx_state_of(handle);
        if (st != IC_TX_WAITING && st != IC_TX_ON) {
            ic_log_u32("cwk.end", (uint32_t)st);
            handle = 0;
        }
    }
}
