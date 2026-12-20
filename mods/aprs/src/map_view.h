/* SPDX-License-Identifier: MIT */
/* The full-screen map of APRS RX: MAP.BIN read from the
 * card a tile at a time into memory borrowed from the firmware's heap, drawn
 * by map_draw.c on the overlay, names in the radio's own font. Call from the
 * worker thread only (card reads, the firmware heap). */
#ifndef MAP_VIEW_H
#define MAP_VIEW_H
#include <stdint.h>
#include "map_draw.h"

enum { MAPV_OK = 0, MAPV_NO_FILE = -1, MAPV_BAD_FILE = -2, MAPV_NO_MEMORY = -3 };

/* the file's header and the tile memory (once); MAPV_* */
int mapv_open(void);
const struct map_head *mapv_head(void);
/* draw the view (v->x0, y0 must be 0; v->w wide, v->h 272) on a cleared screen; kanji names
 * when kanji, else the English ones. marks (or 0) draws the stations after the lines and the
 * scale and credit, before the names: it keeps its boxes with mapv_take, and may ask
 * mapv_free first. Returns MAPV_* */
int mapv_draw(struct map_view *v, int kanji, void (*marks)(const struct map_view *v, const struct map_head *h));
/* a box (inclusive corners) inside the map and touching nothing drawn: 1 */
int mapv_free(int x0, int y0, int x1, int y1);
/* keep a box from names (and record it for the tests' overlap check) */
void mapv_take(int x0, int y0, int x1, int y1);

extern volatile uint32_t aprs_map_nolines;
extern volatile uint32_t aprs_map_abort;   /* set: the drawing stops early (the picture is left as far as it got) */
extern volatile uint32_t aprs_map_lines, aprs_map_tiles, aprs_map_read, aprs_map_labels, aprs_map_ticks;   /* ui.tick periods the last drawing took */

#endif
