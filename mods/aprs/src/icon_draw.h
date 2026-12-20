/* SPDX-License-Identifier: MIT */
/* Drawing a station's picture on the overlay (aprs_icons.h, aprs_icon.h): centred on (cx, cy),
 * APRS_ICON_N square. No picture: a circle in the table's colour with the symbol character;
 * an overlay character on a small dark box in the middle. Thread or ui.tick. */
#ifndef ICON_DRAW_H
#define ICON_DRAW_H
void icon_draw(int cx, int cy, char table, char code);
#endif
