/* SPDX-License-Identifier: MIT */
/* The full-screen map: see map_view.h. */
#include "aprs_big.h"
#include "ic705.h"
#include "ic705_ui.h"
#include "map_view.h"
#include "ui.h"

#define SLOTS_MAX 6u                        /* tiles kept for moving around (one is enough to draw) */
#define LABELS 48u
#define NAME_MAX 60u
enum { SCR_W = (int)IC_SCREEN_W, SCR_H = (int)IC_SCREEN_H };   /* signed: compared with places off the screen */
static const char path[] = "C:\\IC-705\\APRS\\MAP.BIN";

static struct map_head head;
static int state = 1;                       /* 1 not opened yet; else MAPV_* */
static uint8_t *mem;                        /* slots * MAP_TILE_MAX: the firmware heap, else the module heap */
static uint32_t slots;
static struct { int32_t level, tx, ty; uint32_t len, used; } slot[SLOTS_MAX];
static uint8_t *names;                      /* LABELS * NAME_MAX: the names copied out of the tiles */
static uint32_t clock_;
volatile uint32_t aprs_map_lines, aprs_map_tiles, aprs_map_read, aprs_map_labels, aprs_map_ticks;
/* the tests: 1 = draw no lines (map or tracks), so that every lit pixel must be in a recorded box */
volatile uint32_t aprs_map_nolines;
/* a finger on the map: the drawing in progress stops at the next tile or name */
volatile uint32_t aprs_map_abort;
volatile uint32_t aprs_map_stopped;         /* drawings stopped early by a finger (the tests) */

/* the colours of the kinds (map_fmt.h), as tools/aprsmap/preview.py */
static const uint32_t ink[7] = {0xFF1E5AA8u, 0xFF3C78C8u, 0xFF909090u, 0xFF606060u, 0xFFC8A040u, 0xFFE8C860u, 0xFFF08030u};

#ifdef APRS_BIG
static int big_ok(void);
#endif

int mapv_open(void)
{
    if (state != 1)
        return state;
#ifdef APRS_BIG
    if (!big_ok())
        return state = MAPV_NO_MEMORY;
#endif
    uint8_t b[MAP_HEAD + MAP_LEVEL * MAP_LEVELS_MAX];
    int h = ic_file_open(path, 0);
    if (h < 0)
        return state = MAPV_NO_FILE;
    int n = ic_file_read(h, b, sizeof b);
    ic_file_close(h);
    if (n < MAP_HEAD || map_head_read(b, (uint32_t)n, &head))
        return state = MAPV_BAD_FILE;
    /* the firmware lends what leaves it its reserve: as many slots as it will,
     * else two from the module heap */
    for (slots = SLOTS_MAX; slots >= 2u && !mem; slots--)
        mem = (uint8_t *)ic_fw_alloc(slots * MAP_TILE_MAX);
    if (mem)
        slots++;
    else if ((mem = (uint8_t *)ic_alloc(2u * MAP_TILE_MAX)) != 0)
        slots = 2u;
    if (!names)
        names = (uint8_t *)ic_alloc(LABELS * NAME_MAX);
    if (!mem || !names) {
        ic_log_u32("aprs.map_fw_free", ic_fw_free());
        ic_log_u32("aprs.map_heap_left", ic_alloc_left());
        return MAPV_NO_MEMORY;              /* tried again next time */
    }
    ic_log_u32("aprs.map_slots", slots);
    ic_log_u32("aprs.map_levels", head.levels);
    return state = MAPV_OK;
}

const struct map_head *mapv_head(void)
{
    return state == MAPV_OK ? &head : 0;
}

/* tile (level, tx, ty): from memory, or read from the open file h; 0 = empty or unreadable */
static const uint8_t *tile(int h, uint32_t level, int32_t tx, int32_t ty, uint32_t *len)
{
    uint32_t i, old = 0;
    clock_++;
    for (i = 0; i < slots; i++)
        if (slot[i].used && slot[i].level == (int32_t)level && slot[i].tx == tx && slot[i].ty == ty) {
            slot[i].used = clock_;
            *len = slot[i].len;
            return slot[i].len ? mem + i * MAP_TILE_MAX : 0;
        }
    for (i = 1; i < slots; i++)             /* the one used longest ago */
        if (slot[i].used < slot[old].used)
            old = i;
    uint8_t e[MAP_ENTRY];
    uint32_t off = 0, n = 0;
    if (ic_file_seek(h, map_index_at(&head, level, tx, ty)) >= 0 && ic_file_read(h, e, MAP_ENTRY) == MAP_ENTRY) {
        off = (uint32_t)e[0] | (uint32_t)e[1] << 8 | (uint32_t)e[2] << 16 | (uint32_t)e[3] << 24;
        n = (uint32_t)e[4] | (uint32_t)e[5] << 8;
    }
    if (n > MAP_TILE_MAX || (n && (ic_file_seek(h, off) < 0 || ic_file_read(h, mem + old * MAP_TILE_MAX, n) != (int)n)))
        n = 0;
    aprs_map_read += n + MAP_ENTRY;
    slot[old].level = (int32_t)level;
    slot[old].tx = tx;
    slot[old].ty = ty;
    slot[old].len = n;
    slot[old].used = clock_;
    *len = n;
    return n ? mem + old * MAP_TILE_MAX : 0;
}

/* ---- drawing ---- */
struct label { int16_t x, y; uint8_t cls, n; const uint8_t *s; };   /* s: in names[] */
#ifdef APRS_BIG
static struct label *labels;                /* from the heap (mapv_open) */
#else
static struct label labels[LABELS];
#endif
static uint32_t nlabels;

static void line(void *ctx, int x0, int y0, int x1, int y1, uint32_t cls)
{
    (void)ctx;
    aprs_map_lines++;
    if (aprs_map_nolines)
        return;
    const uint32_t c = ink[cls < 7u ? cls : 3u];
    ic_gfx_line(x0, y0, x1, y1, c);
    if (cls >= MAP_C_PRIMARY) {             /* wider: a second line beside it */
        int dx = x1 - x0, dy = y1 - y0;
        if ((dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy))
            ic_gfx_line(x0, y0 + 1 < SCR_H ? y0 + 1 : y0, x1, y1 + 1 < SCR_H ? y1 + 1 : y1, c);
        else
            ic_gfx_line(x0 + 1 < SCR_W ? x0 + 1 : x0, y0, x1 + 1 < SCR_W ? x1 + 1 : x1, y1, c);
    }
}

static int kanji_names;

static void label(void *ctx, int x, int y, uint32_t cls, const uint8_t *en, uint32_t en_n, const uint8_t *ja, uint32_t ja_n)
{
    (void)ctx;
    const uint8_t *s = kanji_names ? ja : en;
    uint32_t n = kanji_names ? ja_n : en_n;
    if (!n || nlabels >= LABELS)
        return;
    struct label *l = &labels[nlabels];
    uint8_t *d = names + nlabels * NAME_MAX;
    nlabels++;
    l->x = (int16_t)x;
    l->y = (int16_t)y;
    l->cls = (uint8_t)cls;
    l->n = (uint8_t)(n > NAME_MAX ? NAME_MAX : n);
    for (uint32_t i = 0; i < l->n; i++)     /* the tile's memory may be used again before placing */
        d[i] = s[i];
    l->s = d;
}

static uint32_t size_of(uint32_t cls)
{
    return cls == MAP_C_CITY ? 17u : 14u;
}

/* the radio's font has no width call in the SDK: a double-byte character as wide as the
 * size, a single byte 3/5 of it (measured on the emulator's screen) */
static int32_t width_of(const uint8_t *s, uint32_t n, uint32_t size)
{
    int32_t w = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t c = s[i];
        if (((c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC)) && i + 1 < n) {
            w += (int32_t)size;
            i++;
        } else {
            w += (int32_t)(size * 3u + 4u) / 5;
        }
    }
    return w;
}

struct box { int16_t x0, y0, x1, y1; };

#define TAKEN (LABELS * 2u + 64u)
#ifdef APRS_BIG
static struct box *taken;
#else
static struct box taken[TAKEN];
#endif
static uint32_t ntaken;
#ifdef APRS_BIG
static int big_ok(void)
{
    if (!labels)
        labels = (struct label *)ic_alloc(sizeof(struct label) * LABELS);
    if (!taken)
        taken = (struct box *)ic_alloc(sizeof(struct box) * TAKEN);
    return labels && taken;
}
#endif
static int32_t area_w = SCR_W;

int mapv_free(int x0, int y0, int x1, int y1)
{
    if (x0 < 0 || y0 < 0 || x1 >= area_w || y1 >= SCR_H)
        return 0;
    for (uint32_t i = 0; i < ntaken; i++)
        if (x0 < taken[i].x1 + 2 && taken[i].x0 < x1 + 2 && y0 < taken[i].y1 + 2 && taken[i].y0 < y1 + 2)
            return 0;
    return 1;
}

void mapv_take(int x0, int y0, int x1, int y1)
{
    if (ntaken < TAKEN) {
        taken[ntaken].x0 = (int16_t)x0;
        taken[ntaken].y0 = (int16_t)y0;
        taken[ntaken].x1 = (int16_t)x1;
        taken[ntaken].y1 = (int16_t)y1;
        ntaken++;
    }
    ui_rec(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
}

static uint32_t colour_of(uint32_t cls)
{
    return cls == MAP_C_STATION ? 0xFFA0DCFFu : cls == MAP_C_LOCAL ? 0xFFA0A0A0u : cls == MAP_C_SUBURB ? 0xFFD7D7D7u : 0xFFFFFFFFu;
}

/* every name's point first (the boxes keep names and stations off them), then the names:
 * bigger places first; right, left, above, below the point; left out when none is free */
static void place(void)
{
    for (uint32_t i = 0; i < nlabels; i++) {
        const struct label *l = &labels[i];
        if (l->x < 1 || l->y < 1 || l->x + 1 >= area_w || l->y + 1 >= SCR_H || !mapv_free(l->x - 1, l->y - 1, l->x + 1, l->y + 1))
            continue;
        ic_gfx_fill((uint32_t)(l->x - 1), (uint32_t)(l->y - 1), 3, 3, colour_of(l->cls));
        mapv_take(l->x - 1, l->y - 1, l->x + 1, l->y + 1);
    }
    for (uint32_t cls = MAP_C_LABEL0; cls <= MAP_C_LOCAL; cls++)
        for (uint32_t i = 0; i < nlabels && !aprs_map_abort; i++) {
            const struct label *l = &labels[i];
            if (l->cls != cls)
                continue;
            const uint32_t size = size_of(cls);
            /* the glyphs land size / 4 below the y given and are size - 1 high (measured on the
             * emulator's screen): the box is where they are */
            const int32_t w = width_of(l->s, l->n, size), hgt = (int32_t)size - 1, drop = (int32_t)size / 4;
            if (w > 240)
                continue;
            const int32_t at[4][2] = {{l->x + 4, l->y - hgt / 2}, {l->x - 4 - w, l->y - hgt / 2},
                                      {l->x - w / 2, l->y - hgt - 3}, {l->x - w / 2, l->y + 3}};
            for (uint32_t k = 0; k < 4; k++) {
                const int32_t x0 = at[k][0], y0 = at[k][1], x1 = x0 + w - 1, y1 = y0 + hgt - 1;
                if (!mapv_free(x0, y0, x1, y1))
                    continue;
                mapv_take(x0, y0, x1, y1);
                /* the text queue holds 32: wait for room (this is the worker) */
                for (uint32_t tries = 0; tries < 50u &&
                     !ic_text_sjis(x0, y0 - drop, (const char *)l->s, (int)l->n, (int)size, colour_of(cls), IC_TEXT_LEFT); tries++)
                    ic_sleep_ms(10);
                aprs_map_labels++;
                break;
            }
        }
}

int mapv_draw(struct map_view *v, int kanji, void (*marks)(const struct map_view *v, const struct map_head *h))
{
    int r = mapv_open();
    if (r != MAPV_OK)
        return r;
    const uint32_t t0 = ic_tick_count();
    kanji_names = kanji;
    aprs_map_lines = aprs_map_tiles = aprs_map_read = aprs_map_labels = 0;
    nlabels = 0;
    ntaken = 0;
    area_w = v->w;
    v->cos_q14 = map_cos_q14(v->lat);
    ui_rec_reset();
    ic_overlay_window(0, IC_SCREEN_H);
    ic_gfx_fill(0, 0, IC_SCREEN_W, IC_SCREEN_H, IC_COL_BG);
    ic_overlay_show(1);
    uint32_t level, px;
    map_zoom(&head, v->z, &level, &px);
    int32_t tx0, ty0, tx1, ty1;
    int h = ic_file_open(path, 0);
    if (h < 0)
        return MAPV_NO_FILE;
    struct map_draw_cb cb = {0, line, label};
    /* a tile at a time: its lines, then its names copied out (they are placed at the end) */
    if (map_tiles(&head, v, &tx0, &ty0, &tx1, &ty1))
        for (int32_t ty = ty0; ty <= ty1; ty++)
            for (int32_t tx = tx0; tx <= tx1; tx++) {
                uint32_t n;
                if (aprs_map_abort)
                    break;
                const uint8_t *p = tile(h, level, tx, ty, &n);
                if (!p)
                    continue;
                aprs_map_tiles++;
                map_draw_tile(&head, v, tx, ty, p, n, 0, &cb);
                map_draw_tile(&head, v, tx, ty, p, n, 1, &cb);
            }
    ic_file_close(h);
    /* the scale bar (bottom left) and the credit (bottom right of the map), kept free of names */
    uint32_t spx, m = map_scale(&head, v, 100, &spx);
    char t[16];
    uint32_t k = 0, val = m >= 1000u ? m / 1000u : m;
    char d[8];
    uint32_t nd = 0;
    do {
        d[nd++] = (char)('0' + val % 10u);
        val /= 10u;
    } while (val);
    while (nd)
        t[k++] = d[--nd];
    t[k++] = ' ';
    if (m >= 1000u)
        t[k++] = 'k';
    t[k++] = 'm';
    t[k] = 0;
    const uint32_t tw = ic_gfx_text_width(t, 1);
    const uint32_t sw = (spx > tw + 4u ? spx : tw + 4u) + 10u;
    ic_gfx_fill(4, 248, sw, 22, 0xC0000000u);
    ic_gfx_fill(8, 264, spx, 2, IC_COL_TEXT);
    ic_gfx_fill(8, 259, 2, 7, IC_COL_TEXT);
    ic_gfx_fill(6u + spx, 259, 2, 7, IC_COL_TEXT);
    ic_gfx_text(12, 251, t, 1, IC_COL_TEXT);
    mapv_take(4, 248, (int)(3u + sw), 269);
    const char *credit = "(c) OpenStreetMap contributors";
    const uint32_t cw = ic_gfx_text_width(credit, 1), cx = (uint32_t)area_w - 6u - cw;
    ic_gfx_fill(cx - 3u, 258, cw + 6u, 14, 0xC0000000u);
    ic_gfx_text(cx, 261, credit, 1, 0xFFC8C8C8u);
    mapv_take((int)cx - 3, 258, (int)(cx + cw + 2u), SCR_H - 1);
    if (aprs_map_abort)
        aprs_map_stopped++;
    if (marks && !aprs_map_abort)
        marks(v, &head);                    /* the stations: before the names, which keep off them */
    if (!aprs_map_abort)
        place();
    aprs_map_ticks = (ic_tick_count() - t0);
    return MAPV_OK;
}
