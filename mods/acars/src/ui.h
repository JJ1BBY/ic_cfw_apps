/* SPDX-License-Identifier: MIT */
/* ACARS RX List on the screen: the places, all in
 * screen pixels. The lower 120 rows; the radio's screen above stays. */
#ifndef ACARS_UI_H
#define ACARS_UI_H
#include <stdint.h>
#include "ac.h"

#define UI_TOP 152u                         /* the first row used */
#define UI_H 120u
#define UI_HEAD_Y 154u                      /* the small letters of the heading */
#define UI_ROW_Y 163u                       /* the list's first row */
#define UI_ROW_H 16u
#define UI_LIST_X 124u                      /* the list's left edge (the scope is x 0..119, a line at 121) */
#define UI_FLAG_X 126u                      /* 16 x 11, a line of 1 around it */
#define UI_AIRCRAFT_X 148u                  /* 7 characters of 12 */
#define UI_FLIGHT_X 238u                    /* 6 */
#define UI_TIME_X 316u                      /* 5: HH:MM */
#define UI_KM_X 382u                        /* 4, right-aligned: ends at 429 */
#define UI_BEARING_X 436u                   /* 16 wide: an arrow toward the aircraft (north up) */
#define UI_SCROLL_X 470u                    /* 6 wide */
#define UI_BOT_Y 247u                       /* the bottom line: 23 high */
#define UI_BOT_H 23u
#define UI_DETAIL_X 124u
#define UI_DETAIL_W 88u
#define UI_INFO_X 218u                      /* "131.450 12:34:56": 16 characters of 12 */
#define UI_UP_X 416u
#define UI_DOWN_X 448u
#define UI_ARROW_W 28u
#define UI_SCOPE_CX 60
#define UI_SCOPE_CY 212
#define UI_SCOPE_R 48

#define UI_DETAIL_COLS 34u                  /* x 4..411: the side buttons are at x 420.. */
#define UI_DETAIL_LINES 12u                 /* y 68 + 16 * line */
#define UI_DETAIL_TEXT 5u                   /* with the aircraft data below: the text's lines shown (y 68..147) */
#define UI_DB_Y 154u                        /* the aircraft data: 7 rows of 16 from here (a line at 150), x 4..411 */
#define UI_DB_ROWS 7u
#define UI_STEP_X 404u                      /* DETAIL's title bar: the previous / next aircraft, 2 buttons of 36 */
#define UI_STEP_W 36u

enum { UI_HIT_NONE, UI_HIT_SCOPE, UI_HIT_ROW, UI_HIT_DETAIL, UI_HIT_UP, UI_HIT_DOWN, UI_HIT_FREQ };

/* what the screen shows: written by the module's hooks (ui.tick, touch) */
struct ui_state {
    const struct ac_table *t;               /* 0 = no memory */
    int32_t sel;                            /* the selected slot, -1 = none */
    uint32_t top;                           /* the first row shown (index into t->order) */
    uint32_t range_km;
    uint32_t freq_hz;
    uint32_t page;                          /* 0 = the list, 1 = DETAIL, 2 = the question "TUNE ... AM?" */
    uint32_t tune_hz;                       /* the frequency asked about */
    uint32_t hidden;                        /* the radio draws where the list is */
    uint32_t own_ok;                        /* the station's position is known (GPS, or the settings) */
    int32_t own[2];                         /* latitude, longitude, 1e-5 degrees */
    const uint32_t *pal;                    /* the flags' 16 colours, or 0 */
    const uint8_t *pics;                    /* AC_MAX pictures of AC_FLAG_BYTES, one a slot */
    uint32_t pic_ok;                        /* bit slot: that slot's picture is there */
    uint32_t db_file;                       /* the card has the aircraft data (ACDB.BIN) */
    const uint8_t *db_rec;                  /* the selected aircraft's record, or 0 */
    uint32_t db_state;                      /* AC_DB_UNKNOWN / FOUND / NOT_FOUND (ac_db.h) */
    uint32_t detail_top;                    /* DETAIL: the first line of the text shown */
};
#define UI_LABELS 5u                        /* aircraft on the scope with their flight written: the newest ones (and the chosen one) */

void ui_open(void);
/* draw what changed (a part a call); call from ui.tick */
void ui_draw(const struct ui_state *s, int running);
/* a touch at (x, y) on the list: what is there; *row = the row touched (0..4) */
int ui_hit(uint32_t x, uint32_t y, uint32_t *row);
/* DETAIL: the side buttons: 1 up, 2 down, 3 back, 0 none */
int ui_detail_side(uint32_t x, uint32_t y);
/* DETAIL: the title bar's buttons: -1 the previous aircraft (up the list), 1 the next, 0 none */
int ui_detail_step(uint32_t x, uint32_t y);
extern volatile uint32_t acars_detail_lines;   /* DETAIL: the text's lines (set when drawn) */

#endif
