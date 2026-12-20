/* SPDX-License-Identifier: MIT */
/* METEOR on the screen: the lower 120 rows under
 * the radio's VFO screen, and the DETAIL page. All in screen pixels. The
 * worker fills a struct ui_view (integers and text only); ui.tick draws it. */
#ifndef METEOR_UI_H
#define METEOR_UI_H
#include <stdint.h>

#define UI_TOP 152u
#define UI_H 120u
#define UI_HEAD_Y 154u
#define UI_ROW_Y 163u
#define UI_ROW_H 16u
#define UI_ROWS 5u
#define UI_LIST_X 124u
#define UI_DATE_X 126u                      /* "12/14 11h": 9 characters of 12 */
#define UI_CODE_X 240u                      /* "GEM*": 4 */
#define UI_STR_X 294u                       /* 3, right-aligned: ends at 329 */
#define UI_ALT_X 336u                       /* 3, right-aligned: ends at 371 */
#define UI_DN_X 380u                        /* 1 */
#define UI_ACT_X 400u                       /* the "active now" dot, 7 x 7 */
#define UI_SCROLL_X 470u
#define UI_BOT_Y 247u
#define UI_BOT_H 23u
#define UI_DETAIL_X 124u
#define UI_DETAIL_W 88u
#define UI_INFO_X 218u                      /* 16 characters of 12: up to 409 */
#define UI_UP_X 416u
#define UI_DOWN_X 448u
#define UI_ARROW_W 28u
#define UI_SKY_CX 60
#define UI_SKY_CY 212
#define UI_SKY_R 48

#define UI_COLS 34u                         /* DETAIL: x 4..411 (the side buttons are at x 420..) */
#define UI_GRAPH_X 4
#define UI_GRAPH_W 408                      /* 17 pixels an hour */
#define UI_GRAPH_Y 140                      /* altitude 90 */
#define UI_GRAPH_H 90                       /* altitude 0 at y 230 */
#define UI_CURVE 49u                        /* every 30 minutes, 00:00 .. 24:00 local */

enum { UI_OK, UI_LOADING, UI_NO_FILE, UI_BAD_FILE, UI_NO_MEMORY };
enum { UI_HIT_NONE, UI_HIT_SKY, UI_HIT_ROW, UI_HIT_DETAIL, UI_HIT_UP, UI_HIT_DOWN, UI_HIT_ECHO_NAME };

struct ui_row {
    char date[10];                          /* "12/14 11h" (local) */
    char code[5];                           /* "ARI*": * = daytime */
    char str[4];                            /* "100", "?" */
    int16_t alt;                            /* the radiant at the peak, here (degrees) */
    char dn;                                /* the peak is in the day / twilight / night */
    uint8_t past, active, used;
};

struct ui_view {
    uint32_t gen;                           /* changes with every new view */
    uint32_t status;                        /* UI_OK ... */
    uint32_t n, cursor, top;                /* events, the chosen one, the first row shown */
    struct ui_row row[UI_ROWS];
    char info[17];                          /* the chosen one: short name and "+3D" / "TODAY" / "-2D" */
    uint32_t sky_now;                       /* the chart: 0 at the chosen peak, 1 now, 2 the echo counter */
    int16_t rad_x, rad_y, sun_x, sun_y;     /* chart positions */
    uint8_t rad_up, sun_up, gps_ok;
    int16_t rad_alt, rad_az;                /* the radiant at the chart's time: altitude, azimuth (degrees) */
    char rad_code[4];
    /* DETAIL */
    char line[6][UI_COLS + 1u];             /* the last: the radiant now */
    int8_t alt_curve[UI_CURVE], sun_curve[UI_CURVE];
    int16_t peak_x, now_x;                  /* graph x of the peak and of now (-1 = not that day) */
    char day[12];                           /* "2026-12-14" under the graph */
};

/* the echo counter (echo.c) on the chart's place (its third page) and the
 * PING mark at the right of the heading */
enum { UI_ECHO_OFF, UI_ECHO_TUNE, UI_ECHO_COUNTING };
#define UI_FREQS 16u
#define UI_LIST_ROWS 4u                     /* the radio's full-screen list: 4 rows of 62 from y 24 */
struct ui_echo {
    uint32_t gen;
    uint32_t state;                         /* UI_ECHO_* */
    uint32_t dial_khz;                      /* the dial frequency to tune to (TUNE) */
    uint32_t hour, ten, total;              /* echoes this UTC hour, these 10 minutes, since started */
    int32_t level_db;                       /* the last 10 ms's ratio, dB */
    uint32_t ping;                          /* 1 for a second after an echo ended */
    uint16_t hist[24];                      /* the last 24 UTC hours, the oldest first (the last is this hour) */
    /* the frequency list (the echo counter's page and the list page) */
    uint32_t n_freqs, active, list_top;     /* entries, the one in use, the list page's first row */
    char name[UI_FREQS][14];                /* "FUKUI 53.755" */
    char value[UI_FREQS][28];               /* "53.754 MHz USB TONE 1000" */
    int32_t tune_r;                         /* the last ic_radio_tune answer (1 = none yet) */
};

void ui_open(void);
/* draw what changed (a part a call); page 0 the band, 1 DETAIL, 2 the frequency list */
void ui_draw(const struct ui_view *v, const struct ui_echo *e, int running, uint32_t page, uint32_t hidden);
int ui_hit(uint32_t x, uint32_t y, uint32_t *row, uint32_t echo_page);
/* the list page: the row touched (0..3), or -1 */
int ui_list_row(uint32_t x, uint32_t y);
int ui_detail_side(uint32_t x, uint32_t y);  /* 1 up, 2 down, 3 back, 0 none */

#endif
