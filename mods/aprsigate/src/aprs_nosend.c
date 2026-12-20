/* SPDX-License-Identifier: MIT */
/* APRS IGATE has no transmitter part: this stands in for aprs_send.c (mods/aprs/src), so the
 * shared aprs.c builds unchanged. Sending is always off and nothing here keys the radio; the
 * module has neither the "tx" permission nor the audio.tx hook. */
#include <stdint.h>
#include "../../aprs/src/aprs_send.h"

volatile uint32_t aprs_tx_on, aprs_tx_req, aprs_tx_step, aprs_tx_why, aprs_tx_sent, aprs_tx_ready, aprs_tx_locked;

void send_init(void)
{
}

void send_files(void)
{
}

void send_files_off(void)
{
}

void send_tick(const struct send_in *in)
{
    (void)in;
    aprs_tx_on = 0;
    aprs_tx_req = 0;
}

void send_stop(void)
{
}
