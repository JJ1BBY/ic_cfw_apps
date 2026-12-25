/* SPDX-License-Identifier: MIT */
/* The chat of the table over the air, DV and FM: one line, the last one
 * sent by anybody at the table, onlookers too. The code is in the part MJNET: mj_chat.c (the lines
 * on the air; portable, the PC tests build it) and chat_ui.c (the screens).
 *
 * On the air a chat line is a line of its own after a line of the table (CR between them, the same
 * transmission), characters 0-9 A-Z like every line, not starting with "MJ": a station with a
 * version that has no chat takes no notice of it.
 *   a player     T, seat * 8 + serial (0..7),                      code, text, crc(4)
 *   an onlooker  U, serial (0..31), length, call sign, tag(3),     code, text, crc(4)
 * code: 1..9 a set phrase (its number), 10..25 a text of 1..16 characters: 7 bits each (0x20..0x5F,
 * 0xA1..0xDF half-width katakana), 5 bits a character on the air. The crc also covers the table's
 * number, so another table's chat is not taken.
 * It is not part of the game's record: a line that is not heard is not asked for again. */
#ifndef MJ_CHAT_H
#define MJ_CHAT_H
#include <stdint.h>
#include "mj_net.h"

#define MJC_TEXT 16                 /* characters of a text (a voiced mark counts as one) */
#define MJC_PHRASES 9
#define MJC_MAXLINE 48              /* U.. with the longest call sign and text: 43 */
#define MJC_QUIET 1500u             /* on its own: so long nobody was heard ... */
#define MJC_QUIET_MORE 2000u        /* ... and up to so much more, at random */
#define MJC_ALONE_GAP 30000u        /* between two transmissions with a chat line alone */
#define MJC_AGAIN 5000u             /* after the radio refused */
#define MJC_TRIES 5

enum { MJC_IDLE, MJC_WAIT, MJC_AIR };                       /* my line */
enum { MJC_PLAYER, MJC_ONLOOKER, MJC_MINE, MJC_MINE_SENT, MJC_MINE_FAILED };   /* the line shown */

typedef struct mjc {
    char out[MJC_TEXT + 1];         /* my line */
    uint8_t st, ser, tries;
    uint8_t rest;                   /* set by the screens: a hand's result is shown (my next line is seconds away) */
    uint32_t quiet_at, quiet_need, next_alone;
    char text[MJC_TEXT + 1];        /* the line shown; empty: none yet */
    char name[MJN_CALL + 1];        /* its sender's call sign (empty: not known) */
    uint8_t kind, seat, rser;
    volatile uint32_t ver;          /* counts the changes of the line shown */
    volatile uint32_t n_say, n_sent, n_alone, n_heard, n_bad, n_failed;
} mjc;

extern const char *const mjc_phrase[MJC_PHRASES];

/* the station's own line: taken for the next chance to send (a line still waiting is replaced) */
void mjc_say(mjc *c, const char *s);
void mjc_init(mjc *c, mjn *n);
/* for mj_net.c */
int mjc_line(const mjc *c, const mjn *n, char *o, int max);  /* my waiting line for the air: its length, 0 none */
void mjc_heard(mjc *c, const mjn *n, const char *l, int len);
void mjc_gone(mjc *c);                                       /* it was handed to the link */
/* every poll: heard = the channel was in use since the last one; 1: send my line on its own now */
int mjc_poll(mjc *c, mjn *n, uint32_t now, int heard);

/* ---- the screens (chat_ui.c), used by ui_main.c through the pointer mjc_open returns ---- */
enum { MJC_ON_GAME, MJC_ON_RESULT, MJC_ON_FINAL };
enum { CH_OFF, CH_PHRASE, CH_ABC, CH_KANA };
typedef struct {
    mjc c;
    void (*draw)(void);             /* the chat line */
    void (*panel)(void);            /* the box of phrases or the keyboard, when open */
    void (*head)(void);             /* the keyboard's first line: what the game does */
    void (*event)(int type, int x, int y, int d);
    int (*hit)(int x, int y);       /* the touch is on the chat line */
    void (*close)(void);            /* the panel shut at once (a call): what is written stays */
    /* from ui_main.c */
    const char *msg;                /* whom the game waits for */
    uint8_t where, turn;            /* MJC_ON_*; my turn */
    uint16_t left;                  /* seconds left for my turn */
    /* to ui_main.c */
    volatile uint8_t open, redraw;  /* CH_*; 1: draw the whole screen again */
    uint8_t sel, edit, slot;
    char in[MJC_TEXT + 1], keep[MJC_TEXT + 1];
    char own[3][MJC_TEXT + 1];      /* the person's own phrases (C:\IC-705\MJCHAT.BIN) */
} mjcu;
mjcu *mjc_open(mjn *n);

#endif
