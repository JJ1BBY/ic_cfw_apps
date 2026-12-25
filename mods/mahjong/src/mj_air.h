/* SPDX-License-Identifier: MIT */
/* The check of the table over the air before it asks to transmit, and while the request waits for a clear
 * channel (this project's common rules for transmitting): the radio would transmit on
 * the frequency it receives the table on. Not so in split, duplex and the satellite mode, and not known
 * (ic_tx_frequency_hz answers 0) is not sent either. The frequency itself is the user's: never changed here. */
#ifndef MJ_AIR_H
#define MJ_AIR_H
#include <stdint.h>
#include "ic705.h"

#define MJ_E_FREQ (-30)                      /* beside the SDK's IC_TX_E_*: refused by this check */
extern volatile int32_t mjdv_err;            /* the last refusal, for the screen (ui_dvport.c) */

static inline int mj_air_here(void)
{
    const uint32_t f = ic_frequency_hz();
    return f != 0 && ic_tx_frequency_hz() == f;
}
#endif
