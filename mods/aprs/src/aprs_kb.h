/* SPDX-License-Identifier: MIT */
/* APRS MSG's keyboard: the keys' places and the editing, plain C (the
 * drawing is ui.c). Two fields: TO (a call sign, 9 characters) and TEXT (a message, 67). Ten
 * keys a row, four rows, and a row of wide keys under them. In TO, ENT or SPACE goes on to TEXT. The same shape as the radio's own
 * keyboards; upper case only. */
#ifndef APRS_KB_H
#define APRS_KB_H
#include <stdint.h>

#define KB_X 10u                            /* the first key's left edge */
#define KB_PITCH 46u
#define KB_W 44u
#define KB_Y 66u
#define KB_ROW 40u
#define KB_H 36u
#define KB_COLS 10u
#define KB_ROWS 4u
#define KB_BOT_Y 228u                       /* the wide keys */
#define KB_BOT_H 40u

enum { KB_NONE = 0, KB_DEL = 1, KB_CANCEL, KB_SYM, KB_SPACE, KB_CLR, KB_ENT };
enum { KB_TO, KB_TEXT };

struct aprs_kb {
    char to[10], text[68];
    uint8_t field;                          /* KB_TO, KB_TEXT */
    uint8_t sym;                            /* the second set of keys */
};

void kb_open(struct aprs_kb *k, const char *to);
/* the key at row r, column c in the set shown: a character, KB_DEL, or 0 */
int kb_key(const struct aprs_kb *k, uint32_t r, uint32_t c);
/* the wide keys: where each is (code KB_CANCEL .. KB_ENT) */
void kb_bottom(int code, uint32_t *x, uint32_t *w);
/* what is at (x, y): a character, KB_*, or KB_NONE */
int kb_hit(const struct aprs_kb *k, uint32_t x, uint32_t y);
/* a key pressed: 0 nothing, 1 changed, 2 the message is ready (ENT in TEXT), 3 CANCEL */
int kb_press(struct aprs_kb *k, int code);

#endif
