/* SDK: text in the radio's own font, MIT, see sdk/LICENSE.
 * The firmware draws it: its text function renders the string with its own
 * fonts (FreeType, OpenVG, the GPU) into a small work surface of ours; the
 * SDK then blends that into the colour layer (overlay.c). No glyph is
 * copied anywhere: every string is drawn by the firmware when asked.
 *
 * The firmware's text calls work only in its display task (no lock, shared
 * buffers), so ic_text() only queues the string; the display.flip hook (the
 * display task, before it shows the next frame) draws what is queued, and
 * ui.tick asks the display task for a frame while something waits (the
 * firmware's own request: a flag and a semaphore). */
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"
#include "l2c.h"

#ifdef IC_TEXT_DRAW
#define TW 240u                          /* the work surface: RGB565, top line first */
#define TH 32u
#define BASE 26u                         /* the baseline in it (sizes up to 24) */
#define MAXLEN 64u
#define NQ 32u                         /* a screen of the radio's parts: ~20 strings */
#define LAYER IC_TEXT_LAYER              /* the firmware's layer whose surface is lent to us while drawing */

uint8_t *ic__ov_buffer_any(uint32_t *stride, uint32_t *lines, uint32_t *colour);
extern volatile uint32_t ic__overlay_locked;
uint32_t ic__ov_index(uint32_t argb);
uint32_t ic__ov_color(uint32_t i);
void ic__ov_flush(uint32_t y0, uint32_t y1);
void *ic__fw_alloc_keep(uint32_t bytes);
void *ic__alloc_uncached(uint32_t bytes);
void ic__text_reserve(void);

struct req {
    int16_t x, y;
    uint8_t size, align, font, len;
    uint32_t argb;
    char sjis[MAXLEN];
};
/* The queue is taken with the work surface (ic__text_reserve), from the SDK's
 * uncached heap, not in the resident part: 2.4 KB more for the modules
 * (2026-12-10). Nothing is queued before it is there. */
static struct req *q;
#define QBYTES (NQ * sizeof(struct req))
static volatile uint32_t q_head, q_tail;             /* head: next to draw (display task); tail: next free */
/* q_head is the display task's alone. The launcher drops what is queued by
 * naming the place (drop_to) and asking (drop_ask); the display task moves
 * q_head there itself. Before, both wrote q_head: a drop while a string was
 * being drawn was undone by the "+ 1" that followed. */
static volatile uint32_t drop_to, drop_ask;
static uint16_t *buf;
static uint32_t buf_cached, surf, ready_tried;
/* The EGL display the work surface was made on. The firmware closes EGL when
 * its screen saver comes on (the display task, 0x2013D298: every layer's
 * surface destroyed, eglTerminate, the handle at IC_TEXT_DISPLAY set to 0) and
 * opens it again when the screen comes back (0x2013D078). The work surface
 * made before is gone then; drawn into, it gave the radio's list all one
 * string after a night of ACARS (2026-12-13). */
static uint32_t surf_dpy;
static volatile uint32_t mem_state;                  /* the surface's memory: 0 not asked, 1 being taken, 2 done */
volatile uint32_t ic__text_surface_remade;           /* the work surface made anew after EGL was closed (tests, the log) */

typedef void (*text_draw_t)(int, const char *, int, int, int, uint32_t, const uint16_t *, int, int);
typedef void (*text_width_t)(const char *, int, int, int, int);   /* the result is a float in s0 */
typedef int (*choose_t)(uint32_t, const int32_t *, uint32_t *, int, int *);
typedef uint32_t (*image_t)(int, int, int, int, void *);
typedef uint32_t (*surface_t)(uint32_t, uint32_t, uint32_t, const int32_t *);
typedef uint32_t (*get_surface_t)(int);
typedef uint32_t (*get_context_t)(void);
typedef int (*make_current_t)(uint32_t, uint32_t, uint32_t, uint32_t);
typedef void (*bind_t)(uint32_t, uint32_t);
typedef void (*clear_t)(uint32_t, uint32_t, uint32_t);
typedef void (*finish_t)(void);
typedef void (*getfv_t)(int, int, float *);
typedef void (*setfv_t)(int, int, const float *);
typedef int (*geti_t)(int);
typedef void (*seti_t)(int, int);
typedef void (*wake_t)(void);
typedef uint32_t (*query_t)(uint32_t, uint32_t, int32_t, int32_t *);
typedef void (*vg_clear_t)(int, int, int, int);

/* Two ways to draw into the work surface:
 * - the IC-705 (IC_TEXT_CONTEXT): its text_draw makes the given layer's surface
 *   current itself, so the work surface is lent to a layer (LAYER) while it draws;
 * - the IC-7300 (IC_TEXT_VG_CLEAR): its text_draw draws into the current surface
 *   and uses the layer only for an origin (a table of 10: layer 0 is the whole
 *   screen, origin at its bottom-left, y up from 272), so the SDK makes the work
 *   surface current itself and clears it with vgClear. */
#if defined(IC_TEXT_VG_CLEAR) && !defined(IC_TEXT_CONTEXT)
#define TEXT_OWN 1
#endif

/* ---- UTF-8 -> Shift_JIS: ASCII, hiragana, katakana and a few marks (their
 * Shift_JIS codes follow the Unicode order); anything else becomes '?'.
 * Kanji: pass Shift_JIS bytes to ic_text_sjis(). ---- */
static uint32_t sjis_of(uint32_t u)
{
    if (u < 0x80u)
        return u;
    if (u >= 0x3041u && u <= 0x3093u)                  /* hiragana */
        return 0x829Fu + (u - 0x3041u);
    if (u >= 0x30A1u && u <= 0x30F6u) {                /* katakana (0x837F is not used) */
        uint32_t c = 0x8340u + (u - 0x30A1u);
        return c >= 0x837Fu ? c + 1u : c;
    }
    switch (u) {
    case 0x3000u: return 0x8140u;                      /* ideographic space */
    case 0x3001u: return 0x8141u;                      /* 、 */
    case 0x3002u: return 0x8142u;                      /* 。 */
    case 0x30FBu: return 0x8145u;                      /* ・ */
    case 0x30FCu: return 0x815Bu;                      /* ー */
    case 0x00B0u: return 0x818Bu;                      /* ° */
    case 0x00D7u: return 0x817Eu;                      /* × */
    default: return '?';
    }
}

static int to_sjis(const char *s, char *out, uint32_t max)
{
    uint32_t n = 0;
    const uint8_t *p = (const uint8_t *)s;
    while (*p) {
        uint32_t u, k;
        if (*p < 0x80u) u = *p, k = 1;
        else if ((*p & 0xE0u) == 0xC0u) u = *p & 0x1Fu, k = 2;
        else if ((*p & 0xF0u) == 0xE0u) u = *p & 0x0Fu, k = 3;
        else u = *p & 0x07u, k = 4;
        for (uint32_t i = 1; i < k; i++) {
            if ((p[i] & 0xC0u) != 0x80u) { k = i; u = '?'; break; }
            u = u << 6 | (p[i] & 0x3Fu);
        }
        p += k;
        uint32_t c = sjis_of(u);
        if (c > 0xFFu) {
            if (n + 2u > max) break;
            out[n++] = (char)(c >> 8);
            out[n++] = (char)c;
        } else {
            if (n + 1u > max) break;
            out[n++] = (char)c;
        }
    }
    return (int)n;
}

static int queue(int x, int y, const char *sjis, int len, int size, uint32_t argb, int align)
{
    if (len <= 0 || (uint32_t)len > MAXLEN || size < 6 || size > 24)
        return 0;
    if (ic__overlay_locked)                            /* held back as the other drawing (the launcher's list) */
        return 0;
    /* several contexts queue (a module's thread, the launcher in the UI task,
     * hooks): one at a time. The one that comes while another is in here gets
     * 0, as from a full queue; nothing waits (this may be a hook). */
    if (!q)                                            /* the queue's memory is not there yet */
        return 0;
    static volatile uint8_t busy;
    if (__atomic_test_and_set(&busy, __ATOMIC_SEQ_CST))
        return 0;
    uint32_t t = q_tail, next = (t + 1u) % NQ;
    if (next == q_head) {
        __atomic_clear(&busy, __ATOMIC_SEQ_CST);
        return 0;                                      /* full */
    }
    struct req *r = &q[t];
    r->x = (int16_t)x; r->y = (int16_t)y; r->size = (uint8_t)size;
    r->align = (uint8_t)(align & 3); r->font = (uint8_t)((align & IC_TEXT_DIGITS) ? 0 : 1);
    r->len = (uint8_t)len; r->argb = argb;
    for (int i = 0; i < len; i++)
        r->sjis[i] = sjis[i];
    __asm__ volatile("dmb" ::: "memory");
    q_tail = next;
    __atomic_clear(&busy, __ATOMIC_SEQ_CST);
    return 1;
}

int ic_text(int x, int y, const char *utf8, int size, uint32_t argb, int align)
{
    char s[MAXLEN];
    if (!utf8)
        return 0;
    return queue(x, y, s, to_sjis(utf8, s, MAXLEN), size, argb, align);
}

int ic_text_sjis(int x, int y, const char *sjis, int len, int size, uint32_t argb, int align)
{
    return queue(x, y, sjis, len, size, argb, align);
}

/* the launcher, before it draws over everything: what modules queued is dropped */
void ic__text_drop(void)
{
    drop_to = q_tail;
    __asm__ volatile("dmb" ::: "memory");
    drop_ask = 1;
}

/* the display task: carry out a drop asked for */
static void take_drop(void)
{
    if (drop_ask) {
        drop_ask = 0;
        __asm__ volatile("dmb" ::: "memory");
        q_head = drop_to;
    }
}

int ic_text_pending(void)
{
    uint32_t h = drop_ask ? drop_to : q_head;
    return (int)((q_tail + NQ - h) % NQ);
}

/* ui.tick (the firmware's UI task): while something waits, ask the display
 * task for a frame, as the firmware does (0x2008F700: flag 2, then release) */
void ic__text_tick(void)
{
    if (!q) {                                        /* the queue's memory, taken in the UI task at the first tick */
        if (mem_state == 0u)
            ic__text_reserve();
        return;
    }
    if ((q_head != q_tail || drop_ask) && *(volatile uint8_t *)IC_TEXT_WAKE_FLAG == 0u) {
        *(volatile uint8_t *)IC_TEXT_WAKE_FLAG = 2u;
        ((wake_t)IC_TEXT_WAKE)();
    }
}

/* ---- the display task ---- */

/* The work surface's memory. The SD loader calls this before any module is in
 * RAM: when the firmware heap refuses and the memory comes from the SDK's own
 * heap, it must lie below the mark that ic__module_end goes back to (runtime.c);
 * taken later, it was given to the next module while the GPU still drew into it. */
void ic__text_reserve(void)
{
    if (__atomic_exchange_n(&mem_state, 1u, __ATOMIC_SEQ_CST) != 0u) {
        if (buf || ready_tried)
            mem_state = 2;                           /* was done already */
        return;                                      /* or another context is at it */
    }
    /* 64-byte aligned (the GPU's lines) */
#ifdef IC_FW_MALLOC
    uint8_t *raw = (uint8_t *)ic__fw_alloc_keep(TW * TH * 2u + 64u);
#else
    uint8_t *raw = 0;                                /* the IC-7300: no firmware heap to borrow from */
#endif
    buf_cached = raw != 0;
    if (!raw)
        raw = (uint8_t *)ic__alloc_uncached(TW * TH * 2u + 64u);
#ifdef IC_HEAP_B_CACHED
    buf_cached = 1;                                  /* the IC-7300: the SDK's second heap is cacheable too */
#endif
    buf = raw ? (uint16_t *)(((uint32_t)raw + 63u) & ~63u) : 0;
    /* the queue in uncached memory (heap_b): the firmware's text drawing hands
     * the string to the GPU, which reads RAM, not the CPU's cache. In the
     * firmware heap (cached) every string came out as the last one written
     * back (1.40A.26 on the radio, 2026-12-10: the list's title and rows all
     * "GEOLOC") */
    if (buf)
        q = (struct req *)ic__alloc_uncached(QBYTES);
    __asm__ volatile("dmb" ::: "memory");
    mem_state = 2;
}

/* Is the work surface still the one we made: EGL open (the handle not 0), the
 * same display, and EGL still knows the surface as 240 x 32 (eglQuerySurface;
 * after EGL was closed and opened again the old handle is unknown, or names
 * another surface). Two EGL calls, once per display.flip with text waiting. */
static int surface_alive(uint32_t dpy)
{
    int32_t w = 0, h = 0;
    if (!dpy || dpy != surf_dpy)
        return 0;
    if (((query_t)IC_TEXT_QUERY_SURFACE)(dpy, surf, 0x3057, &w) != 1u)        /* EGL_WIDTH */
        return 0;
    if (((query_t)IC_TEXT_QUERY_SURFACE)(dpy, surf, 0x3056, &h) != 1u)        /* EGL_HEIGHT */
        return 0;
    return w == (int32_t)TW && h == (int32_t)TH;
}

static int make_surface(void)
{
    uint32_t now = *(volatile uint32_t *)IC_TEXT_DISPLAY;
    if (!now)
        return -1;                                   /* EGL closed (the screen saver): wait, keep what is queued */
    if (surf && !surface_alive(now)) {
        /* EGL was closed and opened again: make the surface anew. The old
         * EGL objects went with eglTerminate. */
        ic_log_u32("sdk.text_surface_lost", surf);
        ic__text_surface_remade++;
        surf = 0;
        ready_tried = 0;
    }
    if (surf)
        return 1;
    if (ready_tried)
        return 0;
    if (mem_state != 2u) {
        ic__text_reserve();
        if (mem_state != 2u)
            return -1;                               /* the loader thread is taking it: next frame */
    }
    ready_tried = 1;
    if (!buf) {
        ic_log("sdk.text_no_buffer");
        return 0;
    }
    uint32_t dpy = *(volatile uint32_t *)IC_TEXT_DISPLAY;
    static const int32_t attr[] = {0x302F, 0, 0x3033, 0x487, 0x303E, 0, 0x3040, 2, 0x3038};
    uint32_t cfg = 0;
    int n = 0;
    ((choose_t)IC_TEXT_CHOOSE_CONFIG)(dpy, attr, &cfg, 1, &n);
    uint32_t img = n ? ((image_t)IC_TEXT_IMAGE)(0, (int)TW, (int)TH, 2, buf) : 0u;
    surf = img ? ((surface_t)IC_TEXT_SURFACE)(dpy, cfg, img, 0) : 0u;
    surf_dpy = dpy;
    ic_log_u32("sdk.text_surface", surf);
    return surf != 0;
}

/* the first `w` columns of every line of the work surface (a string's own
 * width: a short one costs little) */
static void invalidate(uint32_t w)
{
    if (!buf_cached)
        return;
    if (w < TW) {
        for (uint32_t r = 0; r < TH; r++) {
            uint32_t a0 = (uint32_t)(buf + r * TW) & ~31u, e = (uint32_t)(buf + r * TW + w);
            if (ic__l2c_on()) {
                for (uint32_t a = a0; a < e; a += 32u)
                    ic__l2c_drop_line(a);
            }
            for (uint32_t a = a0; a < e; a += 32u)
                __asm__ volatile("mcr p15, 0, %0, c7, c6, 1" :: "r"(a) : "memory");   /* DCIMVAC */
        }
        if (ic__l2c_on())
            ic__l2c_sync();
        __asm__ volatile("dsb" ::: "memory");
        return;
    }
    /* the level 2 cache first (on in the radio, l2c.h): without this the lines
     * read before can come back from there, and every string shows an old one
     * (seen on the radio 2026-12-03) */
    if (ic__l2c_on()) {
        for (uint32_t a = (uint32_t)buf & ~31u; a < (uint32_t)buf + TW * TH * 2u; a += 32u)
            ic__l2c_drop_line(a);
        ic__l2c_sync();
    }
    for (uint32_t a = (uint32_t)buf & ~31u; a < (uint32_t)buf + TW * TH * 2u; a += 32u)
        __asm__ volatile("mcr p15, 0, %0, c7, c6, 1" :: "r"(a) : "memory");   /* DCIMVAC */
    __asm__ volatile("dsb" ::: "memory");
}

/* the work surface's coverage (green, 6 bits) onto the colour layer: column
 * offset ox of the layer is column 0 of the surface, line top of the layer is
 * its line 0 */
static void blend(int ox, int top, uint32_t argb, uint32_t w)
{
    uint32_t stride, lines, colour;
    /* queued while drawing was allowed (queue()): drawn even if the launcher holds the layer now */
    uint8_t *fb = ic__ov_buffer_any(&stride, &lines, &colour);
    if (!fb)
        return;
    if (w > TW)
        w = TW;
    invalidate(w);
    for (uint32_t r = 0; r < TH; r++) {
        int y = top + (int)r;
        if (y < 0 || (uint32_t)y >= lines)
            continue;
        uint8_t *row = fb + (uint32_t)y * stride;
        for (uint32_t c = 0; c < w; c++) {
            int x = ox + (int)c;
            if (x < 0 || x >= 480)
                continue;
            uint32_t cov = buf[r * TW + c] >> 5 & 0x3Fu;
            if (!cov)
                continue;
            uint32_t lvl = (cov + 4u) >> 3;                 /* 8 steps */
            if (!colour) {                                  /* the plain layer: ink 1 from half on */
                if (lvl >= 4u) {
                    uint8_t m = (uint8_t)(0x80u >> (x & 7));
                    row[x >> 3] |= m;
                }
                continue;
            }
            if (lvl > 8u)
                lvl = 8u;
            uint32_t under = ic__ov_color(row[x]), out;
            if (!(under >> 24)) {                           /* over the radio's screen: alpha */
                out = (argb & 0x00FFFFFFu) | (((argb >> 24) * lvl / 8u) << 24);
            } else {
                out = 0xFF000000u;
                for (int s = 0; s < 24; s += 8) {
                    uint32_t a = under >> s & 0xFFu, b = argb >> s & 0xFFu;
                    out |= ((a * (8u - lvl) + b * lvl) / 8u) << s;
                }
            }
            row[x] = (uint8_t)ic__ov_index(out);
        }
    }
    ic__ov_flush(top < 0 ? 0u : (uint32_t)top, (uint32_t)(top + (int)TH));
}

/* the IC-7300's second heap is cacheable: the request (its string) is written
 * out to the RAM before the firmware hands it on (on the IC-705, cached, every
 * string came out as the last one written back) */
static void clean_req(const struct req *r)
{
#ifdef IC_HEAP_B_CACHED
    uint32_t a0 = (uint32_t)r & ~31u, e = (uint32_t)r + sizeof *r;
    for (uint32_t a = a0; a < e; a += 32u)
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(a) : "memory");   /* DCCMVAC */
    __asm__ volatile("dsb" ::: "memory");
    if (ic__l2c_on()) {
        for (uint32_t a = a0; a < e; a += 32u)
            ic__l2c_clean_line(a);
        ic__l2c_sync();
    }
#else
    (void)r;
#endif
}

/* text_width: the firmware returns the width as a float in the VFP register
 * s0 (its hard-float code); the SDK is built without the VFP, so s0 is read
 * right after the call and turned into whole pixels from its bits */
static int width_px(const struct req *r)
{
    uint32_t bits;
    ((text_width_t)IC_TEXT_WIDTH)(r->sjis, r->len, r->font, r->size, 0);
    __asm__ volatile(".fpu vfpv3; vmov %0, s0" : "=r"(bits));
    uint32_t e = bits >> 23 & 0xFFu;
    if ((bits >> 31) || e < 126u)                    /* negative, or below 0.5 */
        return 0;
    if (e > 150u)
        return 0x7FFF;
    uint32_t m = (bits & 0x7FFFFFu) | 0x800000u;     /* value = m * 2^(e - 150) */
    return (int)((m + (1u << (149u - e))) >> (150u - e));   /* rounded */
}

/* display.flip: draw up to PER_FLIP queued strings. Two at first; on the
 * radio a screen of 20 strings then took a third of a second to fill, string
 * by string (2026-12-03). A string now costs its own width only (blend and
 * the cache lines), so four go into one frame. */
#define PER_FLIP 4
void ic__text_flip(void)
{
    if (!q) {                                        /* the queue comes with the surface's memory */
        if (mem_state == 0u)
            ic__text_reserve();
        return;
    }
    take_drop();
    if (q_head == q_tail)
        return;
    int have = make_surface();
    if (have <= 0) {
        /* no surface, for good (0): what waits can never be drawn. Left in the
         * queue, it made ic__text_tick ask the display task for a frame at
         * every ui.tick, for ever */
        if (!have)
            q_head = q_tail;
        return;
    }
    uint32_t dpy = *(volatile uint32_t *)IC_TEXT_DISPLAY;
    uint32_t draw = ((get_surface_t)IC_TEXT_GET_SURFACE)(0x3059), read = ((get_surface_t)IC_TEXT_GET_SURFACE)(0x305A);
    uint32_t ctx = ((get_context_t)IC_TEXT_GET_CONTEXT)();
    float cc[4], go[2];
    ((getfv_t)IC_TEXT_GETFV)(0x1121, 4, cc);                 /* VG_CLEAR_COLOR */
    ((getfv_t)IC_TEXT_GETFV)(0x1122, 2, go);                 /* VG_GLYPH_ORIGIN */
    int mm = ((geti_t)IC_TEXT_GETI)(0x1100);                 /* VG_MATRIX_MODE */
#ifdef TEXT_OWN
    if (((make_current_t)IC_TEXT_MAKE_CURRENT)(dpy, surf, surf, ctx) != 1) {
        ic_log("sdk.text_not_current");
        ((make_current_t)IC_TEXT_MAKE_CURRENT)(dpy, draw, read, ctx);
        return;
    }
    static const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    const uint16_t pos[2] = {0u, (uint16_t)(272u - (TH - BASE))};   /* layer 0: y is counted down from 272 */
    /* one clear and finish first: the first string after eglMakeCurrent did not reach the work
     * surface (the emulator, 2026-12-21: the launcher's title, always the first, was drawn by the
     * firmware and never seen) */
    ((setfv_t)IC_TEXT_SETFV)(0x1121, 4, black);
    ((vg_clear_t)IC_TEXT_VG_CLEAR)(0, 0, (int)TW, (int)TH);
    ((finish_t)IC_TEXT_FINISH)();
#ifdef IC_TEXT_FONT_CACHE
    /* The firmware keeps 3 fonts ready ({font, -, size} in 12-byte entries); a string of one of
     * them is drawn with that ready one, which did not land in the work surface (the emulator,
     * 2026-12-21: the launcher's title, size 14, never seen; size 15 was). While the SDK draws,
     * the entries match no font, so every string takes the font loaded for it (the firmware's
     * own path for the other sizes); put back at the end. Only the display task draws text. */
    volatile uint8_t *fc = (volatile uint8_t *)IC_TEXT_FONT_CACHE;
    uint8_t fc_keep[3];
    for (int i = 0; i < 3; i++) {
        fc_keep[i] = fc[12 * i];
        fc[12 * i] = 0xFFu;
    }
#endif
#else
    volatile uint32_t *s = (volatile uint32_t *)(IC_TEXT_CONTEXT + IC_TEXT_SURFACES_AT + 4u * LAYER);
    volatile uint32_t *w = (volatile uint32_t *)(IC_TEXT_CONTEXT + 4u + 4u * LAYER);
    volatile uint32_t *h = (volatile uint32_t *)(IC_TEXT_CONTEXT + IC_TEXT_HEIGHTS_AT + 4u * LAYER);
    volatile uint32_t *t = (volatile uint32_t *)(IC_TEXT_LAYERS + 8u * LAYER);
    uint32_t ss = *s, sw = *w, sh = *h, t0 = t[0], t1 = t[1];
    *s = surf; *w = TW; *h = TH;
    t[0] = (uint32_t)buf; t[1] = TW | TH << 16;
#endif
    for (int k = 0; k < PER_FLIP; k++) {
        take_drop();                                         /* the launcher opened meanwhile */
        if (q_head == q_tail)
            break;
        struct req *r = &q[q_head];
        clean_req(r);
        int width = width_px(r);
        int left = r->align == IC_TEXT_CENTRE ? r->x - width / 2 : r->align == IC_TEXT_RIGHT ? r->x - width : r->x;
        int top = r->y + (int)r->size - (int)BASE;           /* y is the top of a size-high box */
        if (width > 0) {
            /* one pass: the text's first TW pixels (a longer one is cut) */
#ifdef TEXT_OWN
            ((setfv_t)IC_TEXT_SETFV)(0x1121, 4, black);      /* VG_CLEAR_COLOR */
            ((vg_clear_t)IC_TEXT_VG_CLEAR)(0, 0, (int)TW, (int)TH);
            ((text_draw_t)IC_TEXT_DRAW)(0, r->sjis, r->len, r->font, r->size, 0xFFFFFFFFu, pos, 0, 0);
#else
            ((bind_t)IC_TEXT_BIND)(IC_TEXT_CONTEXT, LAYER);
            ((clear_t)IC_TEXT_CLEAR)(IC_TEXT_CONTEXT, LAYER, 0x000000FFu);
            const uint16_t pos[2] = {0u, (uint16_t)BASE};
            ((text_draw_t)IC_TEXT_DRAW)((int)LAYER, r->sjis, r->len, r->font, r->size, 0xFFFFFFFFu, pos, 0, 0);
#endif
            ((finish_t)IC_TEXT_FINISH)();
            if (!drop_ask)                                   /* dropped while the firmware drew it: not shown */
                blend(left, top, r->argb, (uint32_t)width + 4u);     /* the glyphs' own edges reach a little past the advance */
        }
        if (width <= 0)
            ic_log("sdk.text_no_glyph");                     /* a character the font does not have */
        if (drop_ask)
            continue;                                        /* take_drop() moves q_head */
        q_head = (q_head + 1u) % NQ;
    }
#ifndef TEXT_OWN
    *s = ss; *w = sw; *h = sh;
    t[0] = t0; t[1] = t1;
#elif defined(IC_TEXT_FONT_CACHE)
    for (int i = 0; i < 3; i++)
        fc[12 * i] = fc_keep[i];
#endif
    ((make_current_t)IC_TEXT_MAKE_CURRENT)(dpy, draw, read, ctx);
    ((setfv_t)IC_TEXT_SETFV)(0x1121, 4, cc);
    ((setfv_t)IC_TEXT_SETFV)(0x1122, 2, go);
    ((seti_t)IC_TEXT_SETI)(0x1100, mm);
}
#else
int ic_text(int x, int y, const char *utf8, int size, uint32_t argb, int align)
{
    if (!utf8)
        return 0;
    /* the SDK's font, aligned as asked (on the IC-7300 2026-12-21 a right-aligned "IN RAM" was
     * drawn from its right edge on, and only its "I" was seen) */
    int scale = size >= 14 ? 2 : 1;
    int w = (int)ic_gfx_text_width(utf8, scale);
    int x0 = align == IC_TEXT_CENTRE ? x - w / 2 : align == IC_TEXT_RIGHT ? x - w : x;
    return (int)ic_gfx_text((uint32_t)(x0 < 0 ? 0 : x0), (uint32_t)y, utf8, scale, argb);
}
int ic_text_sjis(int x, int y, const char *sjis, int len, int size, uint32_t argb, int align)
{
    (void)x; (void)y; (void)sjis; (void)len; (void)size; (void)argb; (void)align;
    return 0;
}
int ic_text_pending(void) { return 0; }
void ic__text_reserve(void) {}
void ic__text_tick(void) {}
void ic__text_drop(void) {}
void ic__text_flip(void) {}
#endif

/* display.flip without the launcher (harness.py): the same work as in ic__launcher_flip */
void ic__text_flip_hook(const uint32_t *next)
{
    (void)next;
    ic__text_flip();
}
