/* SPDX-License-Identifier: MIT */
/* APRS MSG (mods/aprsmsg): between the module and the message rules
 * (aprs_msg.c). The rules' state is changed in one place only, ui.tick (msgio_tick): the
 * decoder's thread hands over what it heard through a small queue, the touch handler leaves
 * requests, and the send engine (aprs_send.c, also ui.tick) asks what to send. */
#ifndef APRS_MSGIO_H
#define APRS_MSGIO_H
#include <stdint.h>
#include "aprs_ax25.h"
#include "aprs_parse.h"
#include "aprs_msg.h"

extern volatile uint32_t aprs_msg_gen;      /* changes when the page must be drawn again */
extern volatile uint32_t aprs_msg_unread, aprs_msg_count, aprs_msg_heard_n, aprs_msg_dropped;

/* the worker, once (after the settings): the memory; 1 = ready */
int msgio_init(const char *mycall, uint32_t first_no);
/* the worker: a message packet heard on the radio */
void msgio_heard(const struct aprs_ax25 *x, const struct aprs_info *info);
/* ui.tick: samples = the receive audio's count (9.6 kHz); tx_on: sending is on (else no
 * acknowledgement is kept owed) */
void msgio_tick(uint32_t samples, uint32_t hh, uint32_t mm, uint32_t tx_on);
/* requests (the touch handler); done at the next msgio_tick */
void msgio_new(const char *to, const char *text);
void msgio_cancel(uint32_t i);
void msgio_read(uint32_t i);
/* for the page (ui.tick): 0 before msgio_init */
const struct aprs_msg *msgio_state(void);
/* the send engine (ui.tick): the next information field (MSG_INFO + 1 bytes) and its token;
 * 0 = nothing to send now */
uint32_t msgio_take(char *info, uint32_t *token);
void msgio_sent(uint32_t token);

#endif
