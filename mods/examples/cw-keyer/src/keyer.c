/* Example: text sent by the radio's own CW keyer through the SDK's transmit request (MIT).
 * Built with the setting send = true only, choosing
 * CW KEYER in the launcher sends the setting text. With send = false (the default)
 * ic_tx_request is never called. Tests write cwk_text, cwk_max and cwk_req (1 = send cwk_text
 * once, 2 = end it, 3 = tune to cwk_hz) and read the results below. Everything runs in
 * "ui.tick". */
#include <stdint.h>
#include "ic705.h"

volatile uint32_t cwk_req;          /* 1 = send cwk_text, 2 = ic_tx_end, 3 = ic_radio_tune(cwk_hz) */
char cwk_text[IC_TX_TEXT_MAX + 1] = IC_CFG_TEXT;
uint32_t cwk_max = IC_TX_CW_MAX_MS; /* the request's max_ms */
uint32_t cwk_hz;
int32_t cwk_ret = -100;             /* the last ic_tx_request's answer (-100 = none yet) */
int32_t cwk_state, cwk_tune = 1;    /* ic_tx_state_of(the last handle); the last ic_radio_tune */
uint32_t cwk_sends, cwk_busy, cwk_busy_seen, cwk_wpm;
int32_t cwk_breakin, cwk_tx;

void on_launch(void)
{
    ic_log("cwk.launched");
    cwk_req = 1;
}

void on_tick(void)
{
    uint32_t req = cwk_req;
    if (req) {
        cwk_req = 0;
        if (req == 2) {
            ic_tx_end(cwk_ret);
            ic_log("cwk.stop");
        } else if (req == 3) {
            cwk_tune = ic_radio_tune(cwk_hz);
        } else if (IC_CFG_SEND) {
            struct ic_tx_req r = { IC_TX_CW, 0, 0, cwk_max, 0, cwk_text };
            cwk_ret = ic_tx_request(&r);
            cwk_sends++;
            ic_log_u32("cwk.sent", (uint32_t)cwk_ret);
        }
    }
    cwk_state = ic_tx_state_of(cwk_ret);
    uint32_t b = (uint32_t)ic_cw_busy();
    if (b != cwk_busy)
        ic_log_u32("cwk.busy", b);
    cwk_busy = b;
    cwk_busy_seen |= b;
    cwk_wpm = ic_cw_wpm();
    cwk_breakin = ic_cw_breakin();
    cwk_tx = ic_tx_state();
}
