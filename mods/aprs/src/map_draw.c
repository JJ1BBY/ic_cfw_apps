/* SPDX-License-Identifier: MIT */
/* Drawing MAP.BIN: see map_draw.h. Tile grids are MAP_UNITS (4096) units a
 * tile edge (tools/aprsmap/build.py). Every read of the file's bytes is
 * bounds-checked: a broken file draws less, never reads outside its buffer. */
#include "map_draw.h"
#include "aprs_geo.h"

static uint32_t u16le(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t u32le(const uint8_t *p) { return u16le(p) | u16le(p + 2) << 16; }

int map_head_read(const uint8_t *p, uint32_t n, struct map_head *h)
{
    static const char magic[8] = {'I', 'C', '7', 'M', 'A', 'P', '1', 0};
    if (n < MAP_HEAD)
        return -1;
    for (uint32_t i = 0; i < 8; i++)
        if (p[i] != (uint8_t)magic[i])
            return -1;
    if (u16le(p + 8) != MAP_VERSION)
        return -1;
    h->levels = u16le(p + 10);
    if (h->levels < 1 || h->levels > MAP_LEVELS_MAX || n < MAP_HEAD + MAP_LEVEL * h->levels)
        return -1;
    h->lat_min = (int32_t)u32le(p + 12);
    h->lon_min = (int32_t)u32le(p + 16);
    h->lat_max = (int32_t)u32le(p + 20);
    h->lon_max = (int32_t)u32le(p + 24);
    h->date = u32le(p + 28);
    for (uint32_t i = 0; i < MAP_ATTR; i++)
        h->attr[i] = i + 1 < MAP_ATTR && p[32 + i] >= 0x20 && p[32 + i] <= 0x7E ? (char)p[32 + i] : 0;
    h->attr[MAP_ATTR - 1] = 0;
    for (uint32_t l = 0; l < h->levels; l++) {
        const uint8_t *q = p + MAP_HEAD + MAP_LEVEL * l;
        struct map_level *lv = &h->lv[l];
        lv->tile_e7 = u32le(q);
        lv->lat0 = (int32_t)u32le(q + 4);
        lv->lon0 = (int32_t)u32le(q + 8);
        lv->nx = (uint16_t)u16le(q + 12);
        lv->ny = (uint16_t)u16le(q + 14);
        lv->index = u32le(q + 16);
        if (lv->tile_e7 < 1000u || lv->tile_e7 > 100000000u || !lv->nx || !lv->ny)
            return -1;
    }
    return 0;
}

int32_t map_cos_q14(int32_t lat_e7)
{
    uint32_t a = (uint32_t)(lat_e7 < 0 ? -lat_e7 : lat_e7);
    if (a >= 900000000u)
        return 0;
    uint32_t d = a / 10000000u, f = a % 10000000u / 100000u;            /* degrees, hundredths */
    int32_t c0 = aprs_geo_cos(d), c1 = aprs_geo_cos(d + 1u);
    return c0 + (c1 - c0) * (int32_t)f / 100;
}

void map_zoom(const struct map_head *h, uint32_t z, uint32_t *level, uint32_t *px)
{
    if (z >= MAP_ZOOMS)
        z = MAP_ZOOMS - 1u;
    uint32_t l = z / 2u, extra = 0;
    if (l >= h->levels) {                   /* past the last level: that level drawn larger */
        extra = l - (h->levels - 1u);
        l = h->levels - 1u;
    }
    *level = l;
    *px = (256u << (z % 2u)) << (2u * extra);
}

void map_to_screen(const struct map_head *h, const struct map_view *v, int32_t lat, int32_t lon, int32_t *x, int32_t *y)
{
    uint32_t l, px;
    map_zoom(h, v->z, &l, &px);
    const int64_t t = h->lv[l].tile_e7;
    *x = v->x0 + v->w / 2 + (int32_t)(((int64_t)(lon - v->lon) * px * v->cos_q14 / t) >> 14);
    *y = v->y0 + v->h / 2 + (int32_t)((int64_t)(v->lat - lat) * px / t);
}

void map_from_screen(const struct map_head *h, const struct map_view *v, int32_t x, int32_t y, int32_t *lat, int32_t *lon)
{
    uint32_t l, px;
    map_zoom(h, v->z, &l, &px);
    const int64_t t = h->lv[l].tile_e7;
    const int64_t c = v->cos_q14 > 0 ? v->cos_q14 : 1;
    *lon = v->lon + (int32_t)(((int64_t)(x - v->x0 - v->w / 2) * t << 14) / ((int64_t)px * c));
    *lat = v->lat - (int32_t)((int64_t)(y - v->y0 - v->h / 2) * t / px);
}

static int32_t floor_div(int64_t a, int64_t b)
{
    int64_t q = a / b;
    if ((a % b) && ((a < 0) != (b < 0)))
        q--;
    return (int32_t)q;
}

int map_tiles(const struct map_head *h, const struct map_view *v, int32_t *tx0, int32_t *ty0, int32_t *tx1, int32_t *ty1)
{
    uint32_t l, px;
    map_zoom(h, v->z, &l, &px);
    const struct map_level *lv = &h->lv[l];
    int32_t la0, lo0, la1, lo1;
    map_from_screen(h, v, v->x0, v->y0 + v->h, &la0, &lo0);              /* south-west */
    map_from_screen(h, v, v->x0 + v->w, v->y0, &la1, &lo1);              /* north-east */
    int32_t a = floor_div((int64_t)lo0 - lv->lon0, lv->tile_e7), b = floor_div((int64_t)lo1 - lv->lon0, lv->tile_e7);
    int32_t c = floor_div((int64_t)la0 - lv->lat0, lv->tile_e7), d = floor_div((int64_t)la1 - lv->lat0, lv->tile_e7);
    if (a < 0) a = 0;
    if (c < 0) c = 0;
    if (b >= lv->nx) b = lv->nx - 1;
    if (d >= lv->ny) d = lv->ny - 1;
    *tx0 = a; *tx1 = b; *ty0 = c; *ty1 = d;
    return a <= b && c <= d;
}

uint32_t map_index_at(const struct map_head *h, uint32_t level, int32_t tx, int32_t ty)
{
    const struct map_level *lv = &h->lv[level];
    return lv->index + ((uint32_t)ty * lv->nx + (uint32_t)tx) * MAP_ENTRY;
}

/* Cohen-Sutherland to the drawing area; 0 = nothing left */
static uint32_t outcode(const struct map_view *v, int32_t x, int32_t y)
{
    return (x < v->x0) | (x >= v->x0 + v->w) << 1 | (y < v->y0) << 2 | (y >= v->y0 + v->h) << 3;
}

int map_clip(const struct map_view *v, int32_t *x0, int32_t *y0, int32_t *x1, int32_t *y1)
{
    uint32_t c0 = outcode(v, *x0, *y0), c1 = outcode(v, *x1, *y1);
    const int32_t xl = v->x0, xr = v->x0 + v->w - 1, yt = v->y0, yb = v->y0 + v->h - 1;
    for (int k = 0; k < 8; k++) {
        if (!(c0 | c1))
            return 1;
        if (c0 & c1)
            return 0;
        uint32_t c = c0 ? c0 : c1;
        int64_t x, y;
        int64_t dx = (int64_t)*x1 - *x0, dy = (int64_t)*y1 - *y0;
        if (c & 8) { y = yb; x = *x0 + dx * (yb - *y0) / dy; }
        else if (c & 4) { y = yt; x = *x0 + dx * (yt - *y0) / dy; }
        else if (c & 2) { x = xr; y = *y0 + dy * (xr - *x0) / dx; }
        else { x = xl; y = *y0 + dy * (xl - *x0) / dx; }
        if (c == c0) { *x0 = (int32_t)x; *y0 = (int32_t)y; c0 = outcode(v, *x0, *y0); }
        else { *x1 = (int32_t)x; *y1 = (int32_t)y; c1 = outcode(v, *x1, *y1); }
    }
    return 0;
}

static int varint(const uint8_t *p, uint32_t n, uint32_t *at, uint32_t *out)
{
    uint32_t v = 0;
    for (uint32_t s = 0; s < 32; s += 7) {
        if (*at >= n)
            return -1;
        uint8_t b = p[(*at)++];
        v |= (uint32_t)(b & 0x7F) << s;
        if (!(b & 0x80)) {
            *out = v;
            return 0;
        }
    }
    return -1;
}

static int32_t unzig(uint32_t v)
{
    return (int32_t)(v >> 1) ^ -(int32_t)(v & 1);
}

int map_draw_tile(const struct map_head *h, const struct map_view *v, int32_t tx, int32_t ty,
                  const uint8_t *p, uint32_t n, uint32_t pass, const struct map_draw_cb *cb)
{
    uint32_t l, px;
    map_zoom(h, v->z, &l, &px);
    const struct map_level *lv = &h->lv[l];
    int32_t ox, oy;                                                  /* the tile's north-west corner */
    map_to_screen(h, v, lv->lat0 + (ty + 1) * (int32_t)lv->tile_e7, lv->lon0 + tx * (int32_t)lv->tile_e7, &ox, &oy);
    const int64_t kx = (int64_t)px * v->cos_q14;                    /* x pixels of a tile, << 14 */
    if (n < 2)
        return -1;
    uint32_t count = u16le(p), at = 2;
    for (uint32_t f = 0; f < count; f++) {
        if (at >= n)
            return -1;
        const uint32_t cls = p[at++];
        if (cls < MAP_C_LABEL0) {
            uint32_t pts, zx, zy;
            if (varint(p, n, &at, &pts) || pts < 2 || at + 4 > n)
                return -1;
            int32_t ux = (int32_t)u16le(p + at), uy = (int32_t)u16le(p + at + 2);
            at += 4;
            int32_t sx = ox + (int32_t)((ux * kx) >> 26), sy = oy + (int32_t)(((int64_t)uy * px) >> 12);
            for (uint32_t k = 1; k < pts; k++) {
                if (varint(p, n, &at, &zx) || varint(p, n, &at, &zy))
                    return -1;
                ux += unzig(zx);
                uy += unzig(zy);
                int32_t ex = ox + (int32_t)((ux * kx) >> 26), ey = oy + (int32_t)(((int64_t)uy * px) >> 12);
                if (pass == 0 && cb->line) {
                    int32_t a = sx, b = sy, c = ex, d = ey;
                    if ((a != c || b != d) && map_clip(v, &a, &b, &c, &d))
                        cb->line(cb->ctx, a, b, c, d, cls);
                }
                sx = ex;
                sy = ey;
            }
        } else {
            if (at + 5 > n)
                return -1;
            int32_t ux = (int32_t)u16le(p + at), uy = (int32_t)u16le(p + at + 2);
            uint32_t en_n = p[at + 4];
            const uint8_t *en = p + at + 5;
            at += 5 + en_n;
            if (at + 1 > n)
                return -1;
            uint32_t ja_n = p[at];
            const uint8_t *ja = p + at + 1;
            at += 1 + ja_n;
            if (at > n)
                return -1;
            int32_t sx = ox + (int32_t)((ux * kx) >> 26), sy = oy + (int32_t)(((int64_t)uy * px) >> 12);
            if (pass == 1 && cb->label && !outcode(v, sx, sy))
                cb->label(cb->ctx, sx, sy, cls, en, en_n, ja, ja_n);
        }
    }
    return 0;
}

uint32_t map_scale(const struct map_head *h, const struct map_view *v, uint32_t want_px, uint32_t *px_out)
{
    uint32_t l, px;
    map_zoom(h, v->z, &l, &px);
    /* millimetres a pixel: a tile's edge in latitude is tile_e7 * 1e-7 degrees of 111,195 m */
    const uint64_t mmpp = (uint64_t)h->lv[l].tile_e7 * 111195u / ((uint64_t)px * 10000u);
    uint64_t want = mmpp * want_px / 1000u, step = 1;
    while (step * 10u <= want)
        step *= 10u;
    uint32_t m = (uint32_t)(want >= step * 5u ? step * 5u : want >= step * 2u ? step * 2u : step);
    *px_out = mmpp ? (uint32_t)((uint64_t)m * 1000u / mmpp) : 0;
    return m;
}
