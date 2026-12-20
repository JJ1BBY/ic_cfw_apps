/* SPDX-License-Identifier: MIT */
/* APRS MSG's two pages (mods/aprsmsg/src/msg_ui.c): the messages
 * (page 9) and the keyboard (page 10). Drawn from ui.tick; touches come as places. */
#ifndef APRS_MSGUI_H
#define APRS_MSGUI_H
#include <stdint.h>
#include "aprs_kb.h"

#define UI_MSG_PAGE 9u
#define UI_KB_PAGE 10u
#define MSGUI_ROWS 7u                       /* messages on the page, the newest at the top */
#define MSGUI_Y 28u
#define MSGUI_ROW_H 28u
#define MSGUI_W 412u
#define MSGUI_BOT_Y 226u
#define MSGUI_BOT_H 43u

enum { MSGUI_NONE, MSGUI_NEW, MSGUI_REPLY, MSGUI_CANCEL, MSGUI_UP, MSGUI_DOWN, MSGUI_BACK, MSGUI_ROW };

struct msgui {
    uint32_t top;                           /* rows scrolled (0: the newest at the top) */
    int32_t sel;                            /* the chosen message (its index in the rules' list), -1 none */
    struct aprs_kb kb;
    uint32_t kb_gen;                        /* changes with every key */
    uint32_t notice;                        /* the keyboard: 1 = "TX IS OFF: NOT SENT" */
    uint32_t tx_on;
};

/* the pages: drawn again only when something they show changed (force: always) */
void msgui_draw_list(const struct msgui *u, int force);
void msgui_draw_kb(const struct msgui *u, int force);
/* ui.c's small drawing helpers, shared with these pages (the box of every text is recorded) */
uint32_t ui_txt(uint32_t x, uint32_t y, const char *s, int scale, uint32_t argb);
void ui_two(char *o, uint32_t v);
char *ui_put(char *p, const char *s);
void ui_side(int up, int down, int back);
/* what is at (x, y) on the messages page; for MSGUI_ROW *index is the message there (-1 none) */
int msgui_hit(const struct msgui *u, uint32_t x, uint32_t y, int32_t *index);

#endif
