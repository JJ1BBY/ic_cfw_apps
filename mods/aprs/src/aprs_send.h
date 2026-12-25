/* SPDX-License-Identifier: MIT */
/* APRS TX, the module side: one position beacon at a time, through the
 * radio's own voice TX of memory T7 with its sound replaced (audio.tx). */
#ifndef APRS_SEND_H
#define APRS_SEND_H
#include <stdint.h>

/* why a beacon was not sent (aprs_tx_why) */
enum {
    WHY_NONE, WHY_OFF, WHY_NOT_READY, WHY_CALL, WHY_FREQ, WHY_POS, WHY_TOO_SOON, WHY_HOUR, WHY_BUSY,
    WHY_LOCKED, WHY_TX, WHY_MODE, WHY_FRAME, WHY_TWO_BANDS, WHY_INHIBIT
};
/* the steps (aprs_tx_step) */
enum { STEP_IDLE, STEP_WAIT, STEP_MODE, STEP_KEYED, STEP_TAIL };

extern volatile uint32_t aprs_tx_on, aprs_tx_req, aprs_tx_step, aprs_tx_why, aprs_tx_sent, aprs_tx_ready,
    aprs_tx_locked;
#ifdef IC_CFG_BEACON
/* APRS PLUS: beacons by themselves (aprs_auto.h). aprs_auto_on is the owner's switch on the
 * screen, off at every start and whenever sending is off; _wait: why a due beacon waits
 * (WHY_*, 0: none); _left_s: seconds until the next is due; _min: the interval (the setting) */
extern volatile uint32_t aprs_auto_on, aprs_auto_wait, aprs_auto_left_s, aprs_auto_sent, aprs_auto_min;
/* A2: by speed and turns (setting beacon_mode SMART): the receiver's own speed (0.1 km/h) and
 * course (_ok 0: not known: as stopped), the interval now (s), corners seen */
extern volatile uint32_t aprs_smart_on, aprs_smart_ok, aprs_smart_kmh10, aprs_smart_course, aprs_smart_rate_s,
    aprs_smart_turns;
/* the latest RMC from the hook gps.nmea (mods/aprsplus/src/aprs_gpsrx.c); 1 = read */
struct gps_rx {
    uint32_t seq, valid, speed_ok, kmh10, course_ok, course10;
};
uint32_t aprs_gps_read(struct gps_rx *g);
/* the settings page changed a setting: read the beacon's settings again */
void send_settings(void);
extern volatile uint32_t aprs_set_state, aprs_set_save;
#endif

/* may something go out on `want` (the APRS frequency)? Only when the radio is on it and a transmission
 * would go out on it too: tx is ic_tx_frequency_hz(), another one in split, duplex or a satellite mode,
 * 0 = the radio cannot say: then not (never sent on a guess) */
static inline uint32_t send_freq_ok(uint32_t want, uint32_t rx, uint32_t tx)
{
    return want && rx == want && tx == want;
}

struct send_in {
    uint32_t now;                            /* 9.6 kHz samples (the receive audio: it runs while sending) */
    uint32_t freq_ok;                        /* send_freq_ok() */
    uint32_t busy;                           /* a packet on the channel */
    uint32_t own_ok;
    int32_t lat, lon;                        /* 1e-7 degrees */
#ifdef IC_CFG_BEACON
    /* the receiver's own speed and course (its RMC, about once a second; aprs_gpsrx.c) */
    uint32_t rx_new;                         /* a new RMC since the last tick */
    uint32_t rx_ok, rx_kmh10;                /* a valid fix with a speed; 0.1 km/h */
    uint32_t rx_course_ok, rx_course;        /* degrees */
#endif
};

/* what the TX page shows of the settings */
struct send_view {
    const char *call, *path, *comment;
    char sym[2];                             /* table, code */
    uint32_t amb;
};
void send_view(struct send_view *v);

/* worker: the settings (after ic_settings_load), and a voice memory left by a cut-off session */
void send_init(void);
/* worker, every pass: prepare T7 when sending is turned on, put it back when turned off */
void send_files(void);
/* worker, the module stops: T7 back as it was */
void send_files_off(void);
/* ui.tick */
void send_tick(const struct send_in *in);
/* the module stops or sending is turned off (ui.tick): the transmitter off now */
void send_stop(void);
/* audio.tx */
void on_tx(int16_t *s);

#endif
