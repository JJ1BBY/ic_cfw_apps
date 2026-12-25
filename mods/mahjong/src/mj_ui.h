/* SPDX-License-Identifier: MIT */
/* What the game's screens (ui_main.c) and the chat's (parts/chat_ui.c, in the part MJNET) share:
 * the events, the colours and the drawing helpers of ui_main.c. */
#ifndef MJ_UI_H
#define MJ_UI_H
#include <stdint.h>

enum { EV_TURN = 1, EV_PRESS, EV_EXIT, EV_TAP, EV_MODE, EV_QUIT };

#define C_TABLE 0xFF0C3B26u
#define C_BAR 0xFF202020u
#define C_TEXT 0xFFFFFFFFu
#define C_SUB 0xFFB8C8B8u
#define C_FOCUS 0xFFFFE000u
#define C_RIICHI 0xFFFF5040u
#define C_BOX 0xFF183040u
#define C_BTN 0xFF2E5C78u
#define C_BTN_EDGE 0xFF9CC4DCu
#define C_IVORY 0xFFF4F1E6u
#define C_GOOD 0xFF60E060u
#define C_BAD 0xFFFF8070u

/* ui_main.c */
extern volatile uint32_t mj_rec, mj_nrects;
char *put_s(char *p, const char *s);
char *put_i(char *p, int32_t v, int plus);
int text_w(const char *s, int scale);
void rec(int x, int y, int w, int h);
void raw_text(int x, int y, const char *s, int scale, uint32_t c);
void text(int x, int y, const char *s, int scale, uint32_t c);
void fill(int x, int y, int w, int h, uint32_t c);
void frame2(int x, int y, int w, int h, uint32_t c);
void button(int x, int y, int w, int h, const char *s, int focused);
const char *seat_name(int s);

#endif
