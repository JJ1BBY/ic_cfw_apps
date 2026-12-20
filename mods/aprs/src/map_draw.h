/* SPDX-License-Identifier: MIT */
/* Drawing MAP.BIN (map_fmt.h): integers only, no SDK, no C library. The module
 * and the PC preview (tests/host/map_host.c) use the same file: the caller
 * reads the header and the tiles, this file turns them into screen lines and
 * label points (callbacks). North up; the view is centred on (lat, lon). */
#ifndef MAP_DRAW_H
#define MAP_DRAW_H
#include <stdint.h>
#include "map_fmt.h"

struct map_level {
    uint32_t tile_e7;
    int32_t lat0, lon0;
    uint16_t nx, ny;
    uint32_t index;
};

struct map_head {
    int32_t lat_min, lon_min, lat_max, lon_max;
    uint32_t date;
    uint32_t levels;
    char attr[MAP_ATTR];
    struct map_level lv[MAP_LEVELS_MAX];
};

struct map_view {
    int32_t lat, lon;                       /* the centre, 1e-7 degrees */
    uint32_t z;
    int32_t x0, y0, w, h;                   /* the drawing area on the screen */
    int32_t cos_q14;                        /* cos of the centre's latitude, Q14 (map_cos_q14) */
};

struct map_draw_cb {
    void *ctx;
    void (*line)(void *ctx, int x0, int y0, int x1, int y1, uint32_t cls);
    /* a label's point on the screen (inside the area); names may be empty (n = 0) */
    void (*label)(void *ctx, int x, int y, uint32_t cls, const uint8_t *en, uint32_t en_n,
                  const uint8_t *ja, uint32_t ja_n);
};

/* the header (the first MAP_HEAD + MAP_LEVEL * levels bytes). 0 = ok */
int map_head_read(const uint8_t *p, uint32_t n, struct map_head *h);
/* cos of a latitude (1e-7 degrees), Q14 */
int32_t map_cos_q14(int32_t lat_e7);
/* the level and the pixels a tile's edge takes at zoom z */
void map_zoom(const struct map_head *h, uint32_t z, uint32_t *level, uint32_t *px);
/* the tiles the view needs: the first and last tile x and y (inclusive) of its level;
 * 0 = none (the view is off the map) */
int map_tiles(const struct map_head *h, const struct map_view *v, int32_t *tx0, int32_t *ty0, int32_t *tx1, int32_t *ty1);
/* where tile (tx, ty)'s data is: its index entry's place in the file */
uint32_t map_index_at(const struct map_head *h, uint32_t level, int32_t tx, int32_t ty);
/* a point to the screen (may be outside the area) */
void map_to_screen(const struct map_head *h, const struct map_view *v, int32_t lat, int32_t lon, int32_t *x, int32_t *y);
/* the other way: a screen point to latitude and longitude */
void map_from_screen(const struct map_head *h, const struct map_view *v, int32_t x, int32_t y, int32_t *lat, int32_t *lon);
/* draw one tile's lines (pass 0) or labels (pass 1). 0 = ok, -1 = the data is not well formed */
int map_draw_tile(const struct map_head *h, const struct map_view *v, int32_t tx, int32_t ty,
                  const uint8_t *tile, uint32_t n, uint32_t pass, const struct map_draw_cb *cb);
/* a segment cut to the view's area (Cohen-Sutherland): 0 = nothing of it inside */
int map_clip(const struct map_view *v, int32_t *x0, int32_t *y0, int32_t *x1, int32_t *y1);
/* the scale bar: a round length in metres that takes about want_px pixels; *px its pixels */
uint32_t map_scale(const struct map_head *h, const struct map_view *v, uint32_t want_px, uint32_t *px);

#endif
