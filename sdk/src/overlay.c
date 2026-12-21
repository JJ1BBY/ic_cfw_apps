/* SDK: the VDC5 GR3 layer, which the firmware leaves unused, drawn over the
 * radio's screen. MIT, see sdk/LICENSE.
 *
 * Two forms of the same layer, chosen when it is opened:
 * - colour (CLUT8, 480 bytes a line): 256 colours, each ARGB8888 with its own
 *   alpha. The buffer is borrowed from the firmware heap (cached memory: what
 *   is drawn is written out of the data cache, line by line, before a call
 *   returns). Colour 0 and 1 are the "ink 0 / ink 1" of the plain calls
 *   below; 2 is transparent; the rest are given out by colour (ic__ov_index,
 *   gfx.c draws with them).
 * - plain (CLUT1, 64 bytes a line), when the colour buffer cannot be had:
 *   the uncached SDK heap, two colours.
 * ic_overlay_window() chooses which rows of the buffer are shown, so one
 * buffer serves both a small band and a full-screen panel.
 *
 * What the display controller needs (RZ/A1H hardware manual, chapter 35; the
 * first write to a radio, 2026-12-03, showed coloured vertical stripes without
 * these):
 * - GR3_FLM_RD bit 0 = 1: the frame buffer is read at all (35.1.2 (4)).
 * - GR3_FLM1 FLM_SEL = 1: the frame number comes from the register (35.1.2 (3)).
 * - GR3_FLM5 FLM_LOOP: after LOOP + 1 lines the read starts again at the first
 *   line. 0 showed the first line on every row; the firmware's own layer has
 *   0x7FF (35.1.2 (8)).
 * - GR3_FLM6 RDSWA = 7: the data is taken in 64-bit units; with all three
 *   swaps the first pixel is the byte at the lowest address (35.1.2 (11)).
 * - The base address in 8-byte units and the line offset in 32-byte units
 *   (35.1.2 (7)): the buffer is aligned to 32 bytes, 480 and 64 are multiples.
 * - CLUT8: there are two colour tables at the same address. The one the layer
 *   shows cannot be written; the processor writes the other one, reads it once,
 *   and switches with GR3_CLUT_INT bit 16, which takes effect at the next
 *   frame (35.1.15). clut_step() below keeps both tables the same.
 * - CLUT1 does not use the table: its two colours are GR3_AB10 (pixel 0) and
 *   GR3_AB11 (pixel 1), as alpha, G, B, R from the top byte (35.2.40-41). */
#include <stdint.h>
#include "ic705.h"
#include "l2c.h"

#define GR2 0xFCFF7700u
#define GR3 0xFCFF7780u
#define CLUT3 0xFCFF6C00u
#define REG(a) (*(volatile uint32_t *)(a))
#define W 480u

extern const uint8_t ic__font5x7[95][7];   /* ASCII 32..126 */
static uint8_t *fb;
static uint32_t lines, base_top, shown, stride, deep;   /* deep: 1 = colour (CLUT8) */
/* set by the launcher (launcher.c) while its list is shown: the modules'
 * own drawing is held back until it closes */
volatile uint32_t ic__overlay_locked;

/* the colour table as written to the layer's CLUT (colour form) */
static uint32_t pal[256];
static uint32_t pal_used;
/* pal_dirty: pal[] has colours the shown table does not have yet.
 * clut_phase: 0 = both tables hold what was last written; 1 = a switch has been
 * asked for and the other table still waits for its copy. */
static volatile uint32_t pal_dirty, clut_phase;
#define PAL_FIRST 3u                     /* 0, 1: ink 0 / 1; 2: transparent */

int ic__overlay_ready(void)
{
    return fb != 0;
}

void *ic__alloc_uncached(uint32_t bytes);
void *ic__fw_alloc_keep(uint32_t bytes);
void ic__overlay_reset(void);

static uint32_t win_top, win_h;           /* the rows shown (set_window), to set the layer up again */

static void set_window(uint32_t top, uint32_t height)
{
    win_top = top;
    win_h = height;
    uint32_t v = REG(GR2 + 0x24) >> 16 & 0x7FFu, h = REG(GR2 + 0x28) >> 16 & 0x7FFu;
    REG(GR3 + 0x0C) = (uint32_t)(fb + stride * top);   /* FLM2: first shown row */
    REG(GR3 + 0x18) = ((height - 1u) << 16) | 0x7FFu;  /* FLM5: lines - 1; FLM_LOOP as the firmware's layer */
    REG(GR3 + 0x24) = ((v + base_top + top) << 16) | height;   /* AB2: same origin as the firmware's layer */
    REG(GR3 + 0x28) = (h << 16) | W;                   /* AB3 */
    REG(GR3 + 0x00) = 0x111u;                          /* UPDATE */
}

static void set_clut(uint32_t i, uint32_t argb)
{
    pal[i] = argb;
    pal_dirty = 1;                                     /* reaches the layer in clut_step() */
}

static uint32_t agbr(uint32_t argb)
{
    return (argb & 0xFF000000u) | ((argb >> 8 & 0xFFu) << 16) | ((argb & 0xFFu) << 8) | (argb >> 16 & 0xFFu);
}

static void clut_write(void)
{
    for (uint32_t i = 0; i < 256u; i++)
        REG(CLUT3 + 4u * i) = pal[i];
    (void)REG(CLUT3);                                  /* the read the manual asks for before a switch */
}

/* One step of getting pal[] into the layer; called when a colour changes and
 * from every ui.tick (ic__ov_tick), never waiting for a frame. */
static void clut_step(void)
{
    if (!fb)
        return;
    if (!deep) {
        if (pal_dirty) {
            pal_dirty = 0;
            REG(GR3 + 0x44) = agbr(pal[0]);            /* AB10: pixel 0 */
            REG(GR3 + 0x48) = agbr(pal[1]);            /* AB11: pixel 1 */
            REG(GR3 + 0x00) = 0x111u;
        }
        return;
    }
    if (clut_phase) {
        if (REG(GR3 + 0x00) & 0x10u)
            return;                                    /* the switch has not happened yet (next frame) */
        clut_write();                                  /* the table shown until now gets its copy */
        clut_phase = 0;
    }
    if (pal_dirty) {
        pal_dirty = 0;
        clut_write();                                  /* the table that is not shown */
        REG(GR3 + 0x50) ^= 0x10000u;                   /* GR3_CLUT_INT CLT_SEL: show it from the next frame */
        REG(GR3 + 0x00) = 0x111u;
        clut_phase = 1;
    }
}

#ifdef IC_CAPTURE_BUF
/* screen.capture (the display task): the radio has read its own screen
 * into the capture buffer, 480 x 272, 4 bytes a pixel 0xBBGGRRxx, the bottom row first; the layer
 * is blended in as it is seen (its colours and their alpha), so that BMP and PNG show it too.
 * Nothing when the layer is hidden. */
volatile uint32_t ic__overlay_captured;          /* captures blended (tests) */

void ic__ov_capture(void)
{
    if (!fb || !shown || !win_h)
        return;
    uint32_t *img = (uint32_t *)IC_CAPTURE_BUF;
    for (uint32_t j = 0; j < win_h; j++) {
        const uint32_t sy = base_top + win_top + j;   /* the screen's row */
        if (sy >= 272u)
            break;
        const uint8_t *src = fb + stride * (win_top + j);
        uint32_t *row = img + (271u - sy) * W;
        for (uint32_t x = 0; x < W; x++) {
            const uint32_t i = deep ? src[x] : (uint32_t)(src[x >> 3] >> (7u - (x & 7u)) & 1u);
            const uint32_t c = pal[i], a = c >> 24;
            if (!a)
                continue;
            const uint32_t d = row[x], k = 256u - a - (a >> 7);   /* a 255: k 0 */
            const uint32_t b = ((c & 0xFFu) * (a + (a >> 7)) + (d >> 24) * k) >> 8;
            const uint32_t g = ((c >> 8 & 0xFFu) * (a + (a >> 7)) + (d >> 16 & 0xFFu) * k) >> 8;
            const uint32_t r = ((c >> 16 & 0xFFu) * (a + (a >> 7)) + (d >> 8 & 0xFFu) * k) >> 8;
            row[x] = b << 24 | g << 16 | r << 8 | (d & 0xFFu);
        }
#ifdef IC_HEAP_B_CACHED
        /* out of the data cache into the RAM: the IC-7300's firmware drops the buffer from the
         * cache right after (0x20080308), which would lose what is only in the cache (the
         * IC-705's capture is written without this, and its resident part has no room to spare) */
        for (uint32_t a = (uint32_t)row & ~31u; a < (uint32_t)(row + W); a += 32u)
            __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(a) : "memory");   /* DCCMVAC */
        __asm__ volatile("dsb" ::: "memory");
        if (ic__l2c_on())
            for (uint32_t a = (uint32_t)row & ~31u; a < (uint32_t)(row + W); a += 32u)
                ic__l2c_clean_line(a);
#endif
    }
#ifdef IC_HEAP_B_CACHED
    if (ic__l2c_on())
        ic__l2c_sync();
#endif
    ic__overlay_captured++;
}
#endif

/* the layer's registers that do not change while it is open */
static void layer_setup(void)
{
    REG(GR3 + 0x04) = 1u;                         /* FLM_RD: read the frame buffer */
    REG(GR3 + 0x08) = 0x100u;                     /* FLM1: FLM_SEL = 1 (frame number from FLM3), 32-byte bursts */
    REG(GR3 + 0x10) = stride << 16;               /* FLM3: line offset, frame 0 */
    REG(GR3 + 0x14) = 0u;                         /* FLM4: no frame offset */
    REG(GR3 + 0x1C) = ((deep ? 5u : 7u) << 28) | ((W - 1u) << 16) | (7u << 10);   /* FLM6: CLUT8 or CLUT1, width - 1, RDSWA */
}

/* The firmware's screen saver closes the display (EGL, the GPU) and
 * opens it again on waking; on the radio the layer was not shown after that until the module
 * hid and showed it again (2026-12-13, the AF knob). So, about 25 times a second: when the
 * registers are not what was written, everything is written again, both colour tables too,
 * and the modules are asked to redraw (as when the launcher's list closes). */
volatile uint32_t ic__overlay_restored;          /* times (tests, the log) */
void ic__launcher_redraw(void);

static int layer_lost(void)
{
    return REG(GR3 + 0x04) != 1u || REG(GR3 + 0x10) != stride << 16
        || REG(GR3 + 0x0C) != (uint32_t)(fb + stride * win_top)
        || (REG(GR3 + 0x20) & 3u) != (shown ? 3u : 1u);
}

static void layer_restore(void)
{
    layer_setup();
    REG(GR3 + 0x20) = shown ? 3u : 1u;
    set_window(win_top, win_h);
    clut_phase = 0;                               /* both tables written again (clut_step, two steps) */
    pal_dirty = 1;
    clut_step();
    ic__overlay_restored++;
    ic_log_u32("sdk.overlay_restored", ic__overlay_restored);
    ic__launcher_redraw();
}

void ic__ov_tick(void)
{
    static uint32_t n;
    if (fb && win_h && (++n & 63u) == 0u) {
        int again = layer_lost();
#ifdef IC_TEXT_DISPLAY
        /* also when the firmware has opened the display again (its EGL display handle: 0 while
         * closed), even with the registers as written: twice, the second about 2.5 s later */
        static uint32_t was_closed, wake;
        const uint32_t dpy = *(volatile uint32_t *)IC_TEXT_DISPLAY;
        if (!dpy)
            was_closed = 1;
        else if (was_closed) {
            was_closed = 0;
            wake = 64u;
            again = 1;
            ic_log("sdk.overlay_wake");
        } else if (wake && --wake == 0u)
            again = 1;
#endif
        if (again)
            layer_restore();
    }
    if (pal_dirty || clut_phase)
        clut_step();
}

static void pal_reset(void)
{
    set_clut(0, 0x00000000u);                          /* ink 0: transparent until set */
    set_clut(1, 0xFFFFE000u);                          /* ink 1: yellow until set */
    set_clut(2, 0x00000000u);                          /* always transparent */
    pal_used = PAL_FIRST;
}

/* the lines y0..y1-1 out of the data cache (colour form: cached memory), so
 * that the display controller reads what was drawn */
void ic__ov_flush(uint32_t y0, uint32_t y1)
{
    if (!deep || !fb || y0 >= y1)
        return;
    if (y1 > lines)
        y1 = lines;
    uint32_t a0 = (uint32_t)(fb + stride * y0) & ~31u, e = (uint32_t)(fb + stride * y1);
    for (uint32_t a = a0; a < e; a += 32u)
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(a) : "memory");   /* DCCMVAC */
    __asm__ volatile("dsb" ::: "memory");
    /* the level 2 cache (on in the radio, l2c.h): without this the lines can stay
     * there and the controller shows what was in the RAM before (seen on the
     * radio 2026-12-03: an old screen stayed) */
    if (ic__l2c_on()) {
        for (uint32_t a = a0; a < e; a += 32u)
            ic__l2c_clean_line(a);
        ic__l2c_sync();
    }
}

int ic_overlay_open(uint32_t top, uint32_t height)
{
    if (fb && top == base_top && height <= lines && !ic__overlay_locked) {
        /* already open (the SD loader opens it for the resident part, and a
         * module taken out leaves it): the same buffer again, as new */
        ic__overlay_reset();
        set_window(0, height);
        return 1;
    }
    if (fb || height == 0 || top + height > 272u)
        return 0;
    uint8_t *p = 0;
#if defined(IC_OVERLAY_BUFFER)
    /* a fixed place for the whole screen's colour layer (profile [overlay] buffer: the IC-7300,
     * whose firmware heap is too small for it) */
    p = (uint8_t *)IC_OVERLAY_BUFFER;
#elif defined(IC_OVERLAY_COLOR)
    p = (uint8_t *)ic__fw_alloc_keep(W * height + 32u);
#endif
    if (p) {
        deep = 1;
        stride = W;
    } else {
        p = (uint8_t *)ic__alloc_uncached(64u * height + 32u);
        if (!p)
            return 0;
        deep = 0;
        stride = 64u;
    }
    fb = (uint8_t *)(((uint32_t)p + 31u) & ~31u);     /* the controller reads in 32-byte bursts */
    lines = height;
    base_top = top;
    pal_reset();
    for (uint32_t i = 0; i < stride * lines; i++)
        fb[i] = 0;
    ic__ov_flush(0, lines);
    layer_setup();
    REG(GR3 + 0x20) = 1u;                         /* AB1: hidden until shown */
    set_window(0, height);
    clut_step();
    ic_log_u32(deep ? "sdk.overlay_colour" : "sdk.overlay_plain", stride * height);
    return 1;
}

/* 256 colours (colour form) or 2 (plain form, or not open) */
int ic_gfx_colors(void)
{
    return fb && deep ? 256 : 2;
}

void ic_overlay_color(uint32_t argb)
{
    if (ic__overlay_locked)
        return;
    set_clut(1, argb);
    clut_step();
}

void ic_overlay_background(uint32_t argb)
{
    if (ic__overlay_locked)
        return;
    set_clut(0, argb);
    clut_step();
}

void ic_overlay_window(uint32_t top, uint32_t height)
{
    if (fb && !ic__overlay_locked && height && top + height <= lines)
        set_window(top, height);
}

void ic_overlay_show(int on)
{
    if (!fb || ic__overlay_locked)
        return;
    shown = on ? 1u : 0u;
    clut_step();
    REG(GR3 + 0x20) = on ? 3u : 1u;               /* blend with the lower layer / lower layer only */
    REG(GR3 + 0x00) = 0x111u;
}

void ic_overlay_clear(void)
{
    if (fb && !ic__overlay_locked) {
        uint32_t *p = (uint32_t *)fb, n = stride * lines / 4u;
        for (uint32_t i = 0; i < n; i++)
            p[i] = 0;
        ic__ov_flush(0, lines);
    }
}

/* ---- the colour table (colour form) ---- */

/* the colour's number: an exact one already given out, else a new one, else
 * the nearest (the table full). Alpha 0 is always number 2. */
uint32_t ic__ov_index(uint32_t argb)
{
    if (!(argb >> 24))
        return 2u;
    for (uint32_t i = PAL_FIRST; i < pal_used; i++)
        if (pal[i] == argb)
            return i;
    if (pal_used < 256u) {
        set_clut(pal_used, argb);
        return pal_used++;
    }
    uint32_t best = PAL_FIRST, bd = 0xFFFFFFFFu;
    for (uint32_t i = PAL_FIRST; i < 256u; i++) {
        uint32_t d = 0;
        for (int s = 0; s < 32; s += 8) {
            int a = (int)(argb >> s & 0xFFu) - (int)(pal[i] >> s & 0xFFu);
            d += (uint32_t)(a * a);
        }
        if (d < bd)
            bd = d, best = i;
    }
    return best;
}

uint32_t ic__ov_color(uint32_t i)
{
    return pal[i & 0xFFu];
}

/* the buffer whatever the launcher's hold (text.c: text queued while drawing was allowed) */
uint8_t *ic__ov_buffer_any(uint32_t *str, uint32_t *n, uint32_t *colour)
{
    if (!fb)
        return 0;
    *str = stride;
    *n = lines;
    *colour = deep;
    return fb;
}

/* the buffer for gfx.c: 0 if not open or held back */
uint8_t *ic__ov_buffer(uint32_t *str, uint32_t *n, uint32_t *colour)
{
    if (!fb || ic__overlay_locked)
        return 0;
    *str = stride;
    *n = lines;
    *colour = deep;
    return fb;
}

/* ---- plain drawing (ink 1 / ink 0), both forms ---- */

static void dot(uint32_t x, uint32_t y, int ink)
{
    if (x >= W || y >= lines)
        return;
    if (deep) {
        fb[y * stride + x] = ink ? 1u : 0u;
        return;
    }
    uint8_t m = (uint8_t)(0x80u >> (x & 7u));
    if (ink)
        fb[y * stride + (x >> 3)] |= m;
    else
        fb[y * stride + (x >> 3)] &= (uint8_t)~m;
}

void ic_overlay_paint(uint32_t x, uint32_t y, uint32_t w, uint32_t h, int ink)
{
    if (!fb || ic__overlay_locked || x >= W || y >= lines)
        return;
    if (w > W - x)
        w = W - x;
    if (h > lines - y)
        h = lines - y;
    for (uint32_t j = 0; j < h; j++)
        for (uint32_t i = 0; i < w; i++)
            dot(x + i, y + j, ink);
    ic__ov_flush(y, y + h);
}

void ic_overlay_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    ic_overlay_paint(x, y, w, h, 1);
}

static uint32_t print(uint32_t x, uint32_t y, const char *s, int scale, int ink, int dim)
{
    if (!fb)
        return x;
    uint32_t k2 = scale == 2 ? 2u : 1u;
    for (; *s; s++, x += 6u * k2) {
        int c = (uint8_t)*s;
        if (c < 32 || c > 126 || ic__font5x7[c - 32][0] == 0xFF)
            c = '?';
        const uint8_t *g = ic__font5x7[c - 32];
        for (uint32_t r = 0; r < 7; r++)
            for (uint32_t k = 0; k < 5; k++)
                if (g[r] & (0x10u >> k))
                    for (uint32_t dy = 0; dy < k2; dy++)
                        for (uint32_t dx = 0; dx < k2; dx++)
                            if (!dim || ((x + k2 * k + dx + y + k2 * r + dy) & 1u))
                                dot(x + k2 * k + dx, y + 1u + k2 * r + dy, ink);
    }
    ic__ov_flush(y, y + 8u * k2);
    return x;
}

uint32_t ic_overlay_print(uint32_t x, uint32_t y, const char *s, int scale, int ink)
{
    if (ic__overlay_locked)
        return x;
    return print(x, y, s, scale, ink, 0);
}

/* the launcher: text with every other pixel (a 1-bit layer has no grey) */
uint32_t ic__overlay_print_dim(uint32_t x, uint32_t y, const char *s, int scale)
{
    return print(x, y, s, scale, 1, 1);
}

uint32_t ic_overlay_text(uint32_t x, uint32_t y, const char *s)
{
    return ic_overlay_print(x, y, s, 2, 1);
}

/* as just opened: hidden, cleared, the whole buffer shown when shown, colours
 * as at the start (a module taken out of RAM) */
void ic__overlay_reset(void)
{
    if (!fb)
        return;
    ic__overlay_locked = 0;
    pal_reset();
    shown = 0;
    REG(GR3 + 0x20) = 1u;
    uint32_t *p = (uint32_t *)fb, n = stride * lines / 4u;
    for (uint32_t i = 0; i < n; i++)
        p[i] = 0;
    ic__ov_flush(0, lines);
    set_window(0, lines);
}
