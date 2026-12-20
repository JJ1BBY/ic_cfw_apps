/* SPDX-License-Identifier: MIT */
/* APRS IGATE (mods/aprsigate): the network side. The module has no
 * transmitter part at all (no "tx" permission, no audio.tx hook; aprs_nosend.c stands in for
 * aprs_send.c), so nothing that comes from the network can reach the air. A thread of its
 * own (net_worker) holds the one connection to APRS-IS through the resident's ic_net_* and
 * ic_tcp_*; the decoder's thread never waits for the network. */
#ifndef APRS_NET_H
#define APRS_NET_H
#include <stdint.h>

/* the owner's switches on the APRS NET page: off at every start. aprs_net_igate: packets heard
 * on the radio go to APRS-IS (only while logged in with a passcode the server verified) */
extern volatile uint32_t aprs_net_on, aprs_net_igate;
/* 0 not connected, 1 trying or waiting, 2 logged in */
extern volatile uint32_t aprs_net_link;
/* changes whenever something the page shows changes */
extern volatile uint32_t aprs_net_sum;

/* what the APRS NET page shows */
struct net_view {
    int32_t wlan;                           /* ic_net_state() */
    uint32_t is_state, why;                 /* aprs_is.h: IS_*, IS_WHY_* */
    int32_t err;                            /* the last resolve / open / send / receive error (IC_NET_E_*), 0 none */
    uint32_t lines, connects, retry_s, port;
    uint32_t ip;                            /* the server's address of the last try */
    const char *server, *call, *last;       /* last: the head of the newest line from the server */
    uint32_t pass_set;                      /* a passcode is in the settings (never shown) */
    uint32_t gate_ok;                       /* the setting igate: the [IGATE] button is there */
    uint32_t gated, not_gated, gate_drop;   /* packets heard: sent to APRS-IS / not (the rules) / not (no room) */
    uint32_t pos_on, pos_sent, pos_ok;      /* our position to APRS-IS: the setting, how many, a position known */
    uint32_t net_heard;                     /* lines from the server put into the stations */
};
void net_view(struct net_view *v);
void net_worker(void *arg);

/* the decoder's thread (aprs.c): a frame heard on the radio (aprs_ax25_parse 0): to the IGate */
struct aprs_ax25;
void net_heard(const struct aprs_ax25 *x);
/* the decoder's thread: the next station line from APRS-IS as a frame (x->info points into this
 * file's buffer until the next call); 1 = one */
uint32_t net_take(struct aprs_ax25 *x);

/* from aprs.c: the receive audio's sample count (9.6 kHz, runs while the module is on), and
 * our position (1e-7 degrees; 1 = known) */
uint32_t aprs_net_clock(void);
uint32_t aprs_net_own(int32_t *lat_e7, int32_t *lon_e7);

#endif
