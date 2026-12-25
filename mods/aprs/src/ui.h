/* SPDX-License-Identifier: MIT */
/* APRS RX on the screen: the places, in screen pixels. The list uses the lower
 * 120 rows (as ACARS RX List; the radio's screen above stays); DETAIL and the
 * question use the whole screen. Characters: the SDK's 5 x 7 letters, 12 x 16
 * at scale 2, 6 x 8 at scale 1. */
#ifndef APRS_UI_H
#define APRS_UI_H
#include <stdint.h>
#include "aprs_tab.h"
#include "aprs_big.h"

/* APRS MSG (IC_CFG_MSG, mods/aprsmsg): no map; [MSG] stands where [MAP] is and opens the
 * messages page (9); the keyboard is page 10 (aprs_msgui.h). APRS PLUS with messages (IC_CFG_MSG
 * and IC_CFG_BEACON): the map stays, [MSG] stands where "MSG n" was (always shown). */
#if defined(IC_CFG_MSG) && !defined(IC_CFG_BEACON)
#define APRS_NO_MAP 1
#endif

/* APRS IGATE alone (no transmitter part): [NET] stands where [TX] is and page 4 is the APRS NET
 * page. APRS PLUS with the network (IC_CFG_BEACON and IC_CFG_IGATE): the APRS NET page is page
 * 8, opened by [NET] in the APRS TX page's title bar. */
#if defined(IC_CFG_IGATE) && !defined(IC_CFG_BEACON)
#define APRS_NET_ONLY 1
#define UI_NET_PAGE 4u
#elif defined(IC_CFG_IGATE)
#define UI_NET_PAGE 8u
#define UI_NETB_X 4u                        /* [NET] in the APRS TX page's title bar */
#define UI_NETB_W 60u
#endif

#define UI_TOP 152u
#define UI_H 120u
#define UI_HEAD_Y 154u                      /* the small letters of the heading */
#define UI_ROW_Y 163u
#define UI_ROW_H 16u
#define UI_ROWS 5u
#define UI_TIME_X 4u                        /* HH:MM, 5 characters */
#define UI_CALL_X 72u                       /* 9: "JA1ABC-15" */
#define UI_KM_X 186u                        /* 4, right-aligned: ends at 233 */
#define UI_BEARING_X 238u                   /* 16 wide */
#define UI_TEXT_X 262u                      /* 17 characters: ends at 466 */
#define UI_TEXT_COLS 17u
#define UI_SCROLL_X 470u                    /* 6 wide */
#define UI_BOT_Y 247u                       /* the bottom line: 23 high */
#define UI_BOT_H 23u
#define UI_DETAIL_X 4u
#define UI_DETAIL_W 88u
#define UI_FREQ_X 100u                      /* "144.660", 7 characters */
#define UI_FREQ4_X 95u                      /* "1294.000", 8 characters: 94 px between the two buttons */
#define UI_MAP_X 192u                       /* [MAP]: the full-screen map */
#define UI_MAP_W 64u
#define UI_TX_X 260u                        /* [TX]: the APRS TX page (grey letters: off, orange: on, red: sending) */
#ifdef APRS_NET_ONLY                        /* APRS IGATE: [NET] in its place (the APRS NET page) */
#define UI_TX_W 44u
#define UI_MSG_X 308u
#else
#define UI_TX_W 32u
#define UI_MSG_X 296u                       /* "MSG 12": messages to me not read yet */
#endif
#define UI_MSG_W 84u
#define UI_NOLOG_X 420u                     /* "NO LOG" in the heading row (scale 1, 36 wide) */
#define UI_UP_X 416u
#define UI_DOWN_X 448u
#define UI_ARROW_W 28u

#define UI_DETAIL_COLS 34u                  /* x 4..411: the side buttons are at x 420.. */
#define UI_DETAIL_Y 28u                     /* the first line */
#define UI_DETAIL_LH 17u
#define UI_DETAIL_SHOWN 14u                 /* lines on the page */
#define UI_STEP_X 404u                      /* the title bar: the previous / next station, 2 buttons of 36 */
#define UI_STEP_W 36u
#define UI_DMAP_X 4u                        /* DETAIL's title bar: [MAP] on this station */
#define UI_DMAP_W 60u

enum { UI_HIT_NONE, UI_HIT_ROW, UI_HIT_DETAIL, UI_HIT_UP, UI_HIT_DOWN, UI_HIT_FREQ, UI_HIT_MSG, UI_HIT_MAP, UI_HIT_TX };

/* the APRS TX page (page 4): lines from y 28, two buttons at the bottom, the side's back button */
#define UI_TXB_Y 226u
#define UI_TXB_H 43u
#define UI_TXON_X 4u                        /* [TX: OFF] / [TX: ON] */
#ifdef IC_CFG_BEACON
/* APRS PLUS: [SETTINGS] in the APRS TX page's title bar opens the settings page (page 7):
 * rows a touch moves to their next value */
#define UI_SETB_X 384u
#define UI_SETB_W 92u
#define UI_SET_Y 28u
#define UI_SET_H 32u                        /* a row 30 high, 2 apart */
#define UI_SET_W 412u
#define UI_SET_ROWS 6u
/* 0..5 a row, 7 the back button, -1 nothing */
int ui_set_hit(uint32_t x, uint32_t y);
#endif
#ifdef IC_CFG_BEACON                        /* APRS PLUS: three buttons, [AUTO: OFF] / [AUTO: ON] between */
#define UI_TXON_W 128u
#define UI_AUTO_X 140u
#define UI_AUTO_W 132u
#define UI_SEND_X 280u
#define UI_SEND_W 132u
#else
#define UI_TXON_W 200u
#define UI_SEND_X 212u                      /* [SEND NOW] */
#define UI_SEND_W 200u
#endif

struct ui_state {
    const struct tab *t;                    /* 0 = no memory */
    int32_t sel;                            /* the selected slot, -1 = none */
    uint32_t top;                           /* the first row shown (index into t->order) */
    uint32_t freq_hz;
    uint32_t page;                          /* 0 the list, 1 DETAIL, 2 the question "TUNE ... FM?", 3 the map (drawn by the
                                             * worker), 4 APRS TX, 5 the question "APRS TX ON?" */
    uint32_t tune_hz;
    uint32_t hidden;                        /* the radio draws where the list is */
    uint32_t own_ok;                        /* the station's position is known (GPS, or the settings) */
    int32_t own[2];                         /* 1e-5 degrees */
    uint32_t detail_top;
    uint32_t log_err;                       /* LOG.TXT could not be written */
    uint32_t map_busy;                      /* the worker draws the map (page 3): hands off */
    uint32_t gps_fix;                       /* the radio's GPS has a fix ([MAP] in grey letters without) */
    /* sending (aprs_send.h) */
    uint32_t tx_on, tx_ready, tx_step, tx_why, tx_sent, tx_locked;
    uint32_t tx_hz;                         /* the frequency beacons go out on (the first APRS frequency) */
    uint32_t txf_hz;                        /* on it: where the radio would transmit now (ic_tx_frequency_hz; 0 = not
                                             * known) */
#ifdef IC_CFG_MSG
    uint32_t msg_unread;                    /* messages to us not read yet (aprs_msgio.h) */
#endif
#ifdef IC_CFG_IGATE
    uint32_t net_on, net_link, net_sum;     /* APRS IGATE (aprs_net.h): page 4 is the APRS NET page */
    const uint8_t *net_slot;                /* 1: the slot's station came from APRS-IS (another colour) */
#endif
#ifdef IC_CFG_BEACON
    uint32_t auto_on, auto_wait, auto_left_s, auto_min;   /* beacons by themselves (aprs_send.h) */
    uint32_t smart, smart_ok, smart_kmh10;                /* A2: by speed and turns */
    uint32_t set_state;                     /* the settings page: 0 nothing, 1 saving, 2 saved, 3 not saved */
#endif
};

void ui_open(void);
#ifdef APRS_BIG
int ui_big(void);                            /* the worker, before the first drawing: 1 = the buffers are there */
#endif
/* draw what changed (a part a call); call from ui.tick */
void ui_draw(const struct ui_state *s, int running);
int ui_hit(uint32_t x, uint32_t y, uint32_t *row);
int ui_detail_side(uint32_t x, uint32_t y);  /* 1 up, 2 down, 3 back, 0 none */
int ui_detail_step(uint32_t x, uint32_t y);  /* -1 previous, 1 next, 0 none */
int ui_detail_map(uint32_t x, uint32_t y);   /* 1: DETAIL's [MAP] */
int ui_tx_hit(uint32_t x, uint32_t y);       /* the APRS TX page: 1 [TX: ..], 2 [SEND NOW], 3 back, 0 none */
#ifdef IC_CFG_IGATE
int ui_net_hit(uint32_t x, uint32_t y);      /* the APRS NET page: 1 [NET: ..], 2 [IGATE: ..], 3 back, 0 none */
#endif
/* a red "APRS TX" box at the top of a full-screen page while a beacon goes out (ui.tick) */
void ui_tx_mark(void);
/* the tests' overlap check: a drawn box (map_view.c too), and a new full redraw */
void ui_rec(int x, int y, int w, int h);
void ui_rec_reset(void);
extern volatile uint32_t aprs_detail_lines;
extern volatile uint32_t aprs_draws;
extern volatile uint32_t aprs_layout_seq, aprs_redraw;
/* the map page's column right of the map (x 420..479): +, -, GPS, back */
void ui_map_column(uint32_t z, uint32_t zmax, uint32_t gps_ok);
/* the column's buttons: 1 +, 2 -, 3 GPS, 4 back, 0 none */
int ui_map_hit(uint32_t x, uint32_t y);

#endif
