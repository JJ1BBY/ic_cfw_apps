/* SDK: shapes and the radio's parts in colour on the GR3 layer
 * (sdk/include/ic705_ui.h). MIT, see sdk/LICENSE.
 * The buffer and the colour table are overlay.c's. Every call draws, then
 * writes the lines it touched out of the data cache (colour form). */
#include <stdint.h>
#include "ic705.h"
#include "ic705_ui.h"

#define W 480u
extern const uint8_t ic__font5x7[95][7];
uint8_t *ic__ov_buffer(uint32_t *stride, uint32_t *lines, uint32_t *colour);
uint32_t ic__ov_index(uint32_t argb);
uint32_t ic__ov_color(uint32_t i);
void ic__ov_flush(uint32_t y0, uint32_t y1);

static uint8_t *fb;
static uint32_t stride, lines, colour;

/* the layer for one call; 0 if none */
static int begin(void)
{
    uint32_t s, n, c;
    uint8_t *p = ic__ov_buffer(&s, &n, &c);
    if (!p)
        return 0;                              /* held back: fb stays, a call another context is in goes on */
    fb = p;
    stride = s;
    lines = n;
    colour = c;
    return 1;
}

/* the pixel value for a colour: its number (colour form), or ink 1 / 0 for a
 * light / dark colour (plain form; alpha 0 is ink 0) */
static uint32_t ink(uint32_t argb)
{
    if (colour)
        return ic__ov_index(argb);
    if (!(argb >> 24))
        return 0;
    uint32_t r = argb >> 16 & 0xFFu, g = argb >> 8 & 0xFFu, b = argb & 0xFFu;
    return (r * 3u + g * 6u + b) / 10u >= 0x60u;
}

static void span(int x0, int x1, int y, uint32_t v)   /* x0..x1-1 on line y */
{
    if (y < 0 || (uint32_t)y >= lines)
        return;
    if (x0 < 0)
        x0 = 0;
    if (x1 > (int)W)
        x1 = (int)W;
    if (x0 >= x1)
        return;
    uint8_t *row = fb + (uint32_t)y * stride;
    if (colour) {
        for (int x = x0; x < x1; x++)
            row[x] = (uint8_t)v;
        return;
    }
    for (int x = x0; x < x1; x++) {
        uint8_t m = (uint8_t)(0x80u >> (x & 7));
        if (v)
            row[x >> 3] |= m;
        else
            row[x >> 3] &= (uint8_t)~m;
    }
}

static void pixel(int x, int y, uint32_t v)
{
    span(x, x + 1, y, v);
}

static void flush(int y0, int y1)
{
    ic__ov_flush(y0 < 0 ? 0u : (uint32_t)y0, y1 < 0 ? 0u : (uint32_t)y1);
}

static uint32_t mix(uint32_t a, uint32_t b, uint32_t t, uint32_t n)   /* a + (b - a) * t / n */
{
    uint32_t out = 0;
    for (int s = 0; s < 32; s += 8) {
        int ca = (int)(a >> s & 0xFFu), cb = (int)(b >> s & 0xFFu);
        out |= (uint32_t)(ca + (cb - ca) * (int)t / (int)n) << s;
    }
    return out;
}

void ic_gfx_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t argb)
{
    if (!begin())
        return;
    uint32_t v = ink(argb);
    if (w > 0x7FFFu || h > 0x7FFFu)            /* a negative size (b - a with b < a): nothing, not 4e9 lines */
        return;
    for (uint32_t j = 0; j < h; j++)
        span((int)x, (int)(x + w), (int)(y + j), v);
    flush((int)y, (int)(y + h));
}

/* the colour of line j of h in a top..bottom gradient, in up to 16 steps */
static uint32_t grad(uint32_t top, uint32_t bottom, uint32_t j, uint32_t h)
{
    if (h < 2u)
        return top;
    uint32_t steps = h < 16u ? h : 16u;
    uint32_t k = j * steps / h;                        /* 0..steps-1 */
    return mix(top, bottom, k, steps - 1u ? steps - 1u : 1u);
}

void ic_gfx_vgrad(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t top, uint32_t bottom)
{
    if (!begin())
        return;
    for (uint32_t j = 0; j < h; j++)
        span((int)x, (int)(x + w), (int)(y + j), ink(grad(top, bottom, j, h)));
    flush((int)y, (int)(y + h));
}

static uint32_t isqrt(uint32_t v)
{
    uint32_t r = 0;
    while ((r + 1u) * (r + 1u) <= v)
        r++;
    return r;
}

/* how far in from the side line j of a rounded box of h lines starts (radius
 * r): r - sqrt(r^2 - (r - d - 1)^2) for the line d from the nearer edge
 * (radius 2: the corner pixel of the first and last line left out, as the
 * radio's buttons) */
static uint32_t inset(uint32_t j, uint32_t h, uint32_t r)
{
    uint32_t d = j < h - 1u - j ? j : h - 1u - j;
    if (d >= r)
        return 0;
    uint32_t t = r - d - 1u;
    return r - isqrt(r * r - t * t);
}

void ic_gfx_rrect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t radius,
                  uint32_t top, uint32_t bottom, uint32_t border)
{
    if (!begin() || w < 2u || h < 2u)
        return;
    if (radius > 8u)
        radius = 8u;
    uint32_t vb = border >> 24 ? ink(border) : 0u;
    for (uint32_t j = 0; j < h; j++) {
        uint32_t in = radius ? inset(j, h, radius) : 0u;
        int x0 = (int)(x + in), x1 = (int)(x + w - in);
        if (border >> 24 && (j == 0 || j == h - 1u)) {
            span(x0, x1, (int)(y + j), vb);
            continue;
        }
        if (top >> 24 || bottom >> 24)
            span(x0, x1, (int)(y + j), ink(grad(top, bottom, j, h)));
        if (border >> 24) {
            pixel(x0, (int)(y + j), vb);
            pixel(x1 - 1, (int)(y + j), vb);
            /* the curve: where the inset changes, close the gap on the line */
            if (radius && j > 0) {
                uint32_t prev = inset(j - 1u, h, radius);
                if (prev > in + 1u) {
                    span(x0, (int)(x + prev), (int)(y + j), vb);
                    span((int)(x + w - prev), x1, (int)(y + j), vb);
                }
            }
            if (radius && j + 1u < h) {
                uint32_t next = inset(j + 1u, h, radius);
                if (next > in + 1u) {
                    span(x0, (int)(x + next), (int)(y + j), vb);
                    span((int)(x + w - next), x1, (int)(y + j), vb);
                }
            }
        }
    }
    flush((int)y, (int)(y + h));
}

void ic_gfx_frame(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t radius, uint32_t argb)
{
    ic_gfx_rrect(x, y, w, h, radius, 0u, 0u, argb);
}

void ic_gfx_line(int x0, int y0, int x1, int y1, uint32_t argb)
{
    if (!begin())
        return;
    uint32_t v = ink(argb);
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int e = dx + dy, ya = y0 < y1 ? y0 : y1, yb = y0 < y1 ? y1 : y0;
    for (;;) {
        pixel(x0, y0, v);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * e;
        if (e2 >= dy)
            e += dy, x0 += sx;
        if (e2 <= dx)
            e += dx, y0 += sy;
    }
    flush(ya, yb + 1);
}

void ic_gfx_tri(int x0, int y0, int x1, int y1, int x2, int y2, uint32_t argb)
{
    if (!begin())
        return;
    uint32_t v = ink(argb);
    int ya = y0, yb = y0;
    if (y1 < ya) ya = y1;
    if (y2 < ya) ya = y2;
    if (y1 > yb) yb = y1;
    if (y2 > yb) yb = y2;
    const int px[3] = {x0, x1, x2}, py[3] = {y0, y1, y2};
    for (int y = ya; y <= yb; y++) {
        /* the crossings of the line's middle (y + 0.5) with the three edges, in 1/2 pixels */
        int lo = 1 << 30, hi = -(1 << 30), n = 0;
        for (int i = 0; i < 3; i++) {
            int ax = px[i], ay = py[i], bx = px[(i + 1) % 3], by = py[(i + 1) % 3];
            if (ay == by)
                continue;
            int y2x = 2 * y + 1;                          /* 2 * (y + 0.5) */
            if ((y2x < 2 * ay && y2x < 2 * by) || (y2x > 2 * ay && y2x > 2 * by))
                continue;
            int xc = ax + (bx - ax) * (y2x - 2 * ay) / (2 * (by - ay));
            if (xc < lo) lo = xc;
            if (xc > hi) hi = xc;
            n++;
        }
        if (n >= 2)
            span(lo, hi + 1, y, v);
    }
    flush(ya, yb + 1);
}

void ic_gfx_circle(int cx, int cy, int r, uint32_t argb, int filled)
{
    if (!begin() || r < 0)
        return;
    uint32_t v = ink(argb);
    int x = r, y = 0, e = 1 - r;
    while (x >= y) {
        if (filled) {
            span(cx - x, cx + x + 1, cy + y, v);
            span(cx - x, cx + x + 1, cy - y, v);
            span(cx - y, cx + y + 1, cy + x, v);
            span(cx - y, cx + y + 1, cy - x, v);
        } else {
            pixel(cx + x, cy + y, v); pixel(cx - x, cy + y, v);
            pixel(cx + x, cy - y, v); pixel(cx - x, cy - y, v);
            pixel(cx + y, cy + x, v); pixel(cx - y, cy + x, v);
            pixel(cx + y, cy - x, v); pixel(cx - y, cy - x, v);
        }
        y++;
        if (e < 0) {
            e += 2 * y + 1;
        } else {
            x--;
            e += 2 * (y - x) + 1;
        }
    }
    flush(cy - r, cy + r + 1);
}

uint32_t ic_gfx_text_width(const char *s, int scale)
{
    uint32_t n = 0;
    while (s && s[n])
        n++;
    uint32_t k = scale < 1 ? 1u : scale > 4 ? 4u : (uint32_t)scale;
    return n ? n * 6u * k - k : 0u;                    /* no gap after the last letter */
}

uint32_t ic_gfx_text(uint32_t x, uint32_t y, const char *s, int scale, uint32_t argb)
{
    if (!begin() || !s)
        return x;
    uint32_t k = scale < 1 ? 1u : scale > 4 ? 4u : (uint32_t)scale;
    uint32_t v = ink(argb), x0 = x;
    for (; *s; s++, x += 6u * k) {
        int c = (uint8_t)*s;
        if (c < 32 || c > 126 || ic__font5x7[c - 32][0] == 0xFF)
            c = '?';
        const uint8_t *g = ic__font5x7[c - 32];
        for (uint32_t r = 0; r < 7u; r++)
            for (uint32_t i = 0; i < 5u; i++)
                if (g[r] & (0x10u >> i))
                    for (uint32_t dy = 0; dy < k; dy++)
                        span((int)(x + k * i), (int)(x + k * i + k), (int)(y + k * r + dy), v);
    }
    (void)x0;
    flush((int)y, (int)(y + 7u * k));
    return x;
}

void ic_gfx_dim(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t alpha)
{
    if (!begin())
        return;
    if (!colour) {
        /* plain layer: no shades; leave it */
        return;
    }
    /* each colour number in the area -> a darker one (once per number) */
    /* done: a bit per number, on the stack (the resident part's RAM counts
     * against the module area) */
    static uint8_t map[256];
    uint32_t done[8] = {0};
    uint32_t keep = 255u - (alpha > 255u ? 255u : alpha);
    for (uint32_t j = y; j < y + h && j < lines; j++) {
        uint8_t *row = fb + j * stride;
        for (uint32_t i = x; i < x + w && i < W; i++) {
            uint8_t c = row[i];
            if (!(done[c >> 5] >> (c & 31u) & 1u)) {
                uint32_t a = ic__ov_color(c);
                uint32_t out;
                if (!(a >> 24)) {
                    out = alpha << 24;                     /* the radio's screen, darkened */
                } else {
                    out = a & 0xFF000000u;
                    for (int s = 0; s < 24; s += 8)
                        out |= ((a >> s & 0xFFu) * keep / 255u) << s;
                }
                map[c] = (uint8_t)ic__ov_index(out);
                done[c >> 5] |= 1u << (c & 31u);
            }
            row[i] = map[c];
        }
    }
    flush((int)y, (int)(y + h));
}

/* ---- the radio's parts ---- */

/* text of the parts: the radio's font (ic_text, queued), or the 5 x 7
 * letters when it cannot be queued. y_top is the top of a size-high box. */
static void label(uint32_t x, uint32_t y_top, const char *s, int size, uint32_t argb, int align)
{
    if (!s || ic_text((int)x, (int)y_top, s, size, argb, align))
        return;
    int scale = size >= 14 ? 2 : 1;
    uint32_t w = ic_gfx_text_width(s, scale);
    uint32_t x0 = align == IC_TEXT_CENTRE ? x - w / 2u : align == IC_TEXT_RIGHT ? x - w : x;
    ic_gfx_text(x0, y_top + (uint32_t)(size - 7 * scale) / 2u, s, scale, argb);
}

struct face { uint32_t edge, top, bottom, text; };
static const struct face faces[4] = {
    {0xFF3C3C3Eu, 0xFF2C2F2Cu, 0xFF101010u, IC_COL_TEXT},          /* dark */
    {0xFF737173u, 0xFF656865u, 0xFF393739u, IC_COL_TEXT},          /* grey */
    {0xFF5A718Bu, 0xFF31557Bu, 0xFF102C4Au, IC_COL_TEXT},          /* blue */
    {0xFF4185B4u, 0xFF7BCEE6u, 0xFF31697Bu, IC_COL_TEXT_ON_LIGHT}, /* light */
};
/* pressed (measured with the finger kept down): the
 * same faces at about half the brightness; white text turns #7b7d7b, the
 * light button's black text stays black */
static const struct face pressed[4] = {
    {0xFF181C18u, 0xFF101410u, 0xFF000400u, IC_COL_TEXT_PRESSED},  /* dark */
    {0xFF313431u, 0xFF293029u, 0xFF181818u, IC_COL_TEXT_PRESSED},  /* grey */
    {0xFF293441u, 0xFF102839u, 0xFF001420u, IC_COL_TEXT_PRESSED},  /* blue */
    {0xFF184052u, 0xFF39656Au, 0xFF103039u, IC_COL_TEXT_ON_LIGHT}, /* light */
};

void ic_ui_panel(void)
{
    ic_gfx_fill(0, 0, W, 272, IC_COL_BG);
}

void ic_ui_title(const char *title, const char *page)
{
    ic_gfx_fill(0, 0, W, 24, IC_COL_TITLE_BG);
    ic_gfx_fill(0, 0, W, 1, IC_COL_FRAME);
    ic_gfx_fill(0, 23, W, 1, IC_COL_FRAME);
    /* the radio: size 14, baseline 16, title centred at 240, "1/4" right at 469 */
    label(240, 2, title, 14, IC_COL_TEXT, IC_TEXT_CENTRE);
    label(469, 2, page, 14, IC_COL_TEXT, IC_TEXT_RIGHT);
}

void ic_ui_button(uint32_t x, uint32_t y, uint32_t w, uint32_t h, int style, int state,
                  const char *name, const char *value)
{
    int k = style < 0 || style > 3 ? 0 : style;
    const struct face *f = state == IC_STATE_PRESSED ? &pressed[k] : &faces[k];
    uint32_t top = f->top, bottom = f->bottom, text = f->text;
    if (state == IC_STATE_ON_TEAL || state == IC_STATE_ON_ORANGE) {
        /* the ring of a button that is on: 3 pixels outside the button */
        uint32_t ring = state == IC_STATE_ON_TEAL ? IC_COL_TEAL : IC_COL_ORANGE_RING;
        uint32_t edge = state == IC_STATE_ON_TEAL ? IC_COL_TEAL_EDGE : IC_COL_ORANGE_EDGE;
        ic_gfx_rrect(x - 3u, y - 3u, w + 6u, h + 6u, 3, ring, ring, edge);
        ic_gfx_rrect(x - 1u, y - 1u, w + 2u, h + 2u, 2, ring, ring, 0);
    }
    ic_gfx_rrect(x, y, w, h, 2, top, bottom, f->edge);
    if (state == IC_STATE_OFF)
        text = IC_COL_TEXT_OFF;
    /* name 18 and value 14 (measured heights 14 and 12 pixels) */
    uint32_t th = value ? 18u + 8u + 14u : 18u;
    uint32_t ty = y + (h - th) / 2u;
    label(x + w / 2u, ty, name, 18, text, IC_TEXT_CENTRE);
    label(x + w / 2u, ty + 26u, value, 14,
          state == IC_STATE_OFF ? IC_COL_TEXT_OFF
          : state == IC_STATE_PRESSED ? IC_COL_TEXT_VALUE_PRESSED : IC_COL_TEXT_VALUE, IC_TEXT_CENTRE);
}

void ic_ui_list_row(uint32_t row, const char *name, const char *value, int selected)
{
    uint32_t y = 24u + 62u * row;
    /* selected 2: the finger is on the row (measured: #294c62, text black) */
    ic_gfx_fill(0, y, 413, 61, selected == 2 ? IC_COL_ROW_PRESSED : selected ? IC_COL_SELECT : IC_COL_BG);
    ic_gfx_fill(0, y + 61u, 413, 1, IC_COL_FRAME);
    ic_gfx_fill(0, y, 1, 62, IC_COL_FRAME);            /* the screen's edge */
    /* the cursor row's text is black (measured: the radio draws it 0x000000FF) */
    uint32_t ink = selected ? IC_COL_TEXT_ON_LIGHT : IC_COL_TEXT;
    /* the radio: names size 18, baseline 37 below the row's top (x 12, or 58 after an
     * icon); a value at the bottom right (size 17, right edge 401) */
    if (value) {
        label(12, y + 6u, name, 18, ink, IC_TEXT_LEFT);
        label(401, y + 36u, value, 17, selected ? IC_COL_TEXT_ON_LIGHT : IC_COL_TEXT_SUB, IC_TEXT_RIGHT);
    } else {
        label(12, y + 19u, name, 18, ink, IC_TEXT_LEFT);
    }
}

void ic_ui_scrollbar(uint32_t first, uint32_t shown, uint32_t total)
{
    ic_gfx_fill(413, 24, 1, 248, IC_COL_FRAME);
    ic_gfx_fill(419, 24, 1, 248, IC_COL_FRAME);
    ic_gfx_fill(414, 24, 5, 247, IC_COL_BG);
    if (!total)
        return;
    if (shown > total)
        shown = total;
    uint32_t len = 247u * shown / total, at = 247u * first / total;
    if (len < 8u)
        len = 8u;
    if (at + len > 247u)
        at = 247u - len;
    ic_gfx_fill(414, 24u + at, 5, len, IC_COL_SCROLL);
}

static void arrow_up(uint32_t cx, uint32_t cy, uint32_t argb)
{
    ic_gfx_tri((int)cx - 9, (int)cy + 6, (int)cx + 9, (int)cy + 6, (int)cx, (int)cy - 8, argb);
}

static void arrow_down(uint32_t cx, uint32_t cy, uint32_t argb)
{
    ic_gfx_tri((int)cx - 9, (int)cy - 6, (int)cx + 9, (int)cy - 6, (int)cx, (int)cy + 8, argb);
}

/* the "back" mark: a hook to the left with an arrow head */
static void back_mark(uint32_t cx, uint32_t cy, uint32_t argb)
{
    ic_gfx_fill(cx - 6u, cy - 6u, 14, 3, argb);                       /* top bar */
    ic_gfx_fill(cx + 6u, cy - 6u, 3, 10, argb);                       /* right side */
    ic_gfx_fill(cx - 4u, cy + 2u, 13, 3, argb);                       /* bottom bar */
    ic_gfx_tri((int)cx - 12, (int)cy + 3, (int)cx - 4, (int)cy - 3, (int)cx - 4, (int)cy + 9, argb);
}

void ic_ui_side_buttons(int up, int down, int back)
{
    ic_gfx_fill(420, 24, 59, 248, IC_COL_BG);
    /* 2: pressed (the dark button's pressed face, the mark #7b7d7b) */
    if (up) {
        ic_ui_button(422, 26, 55, 86, IC_BTN_DARK, up == 2 ? IC_STATE_PRESSED : IC_STATE_NORMAL, 0, 0);
        arrow_up(449, 68, up == 2 ? IC_COL_TEXT_PRESSED : IC_COL_TEXT);
    }
    if (down) {
        ic_ui_button(422, 119, 55, 86, IC_BTN_DARK, down == 2 ? IC_STATE_PRESSED : IC_STATE_NORMAL, 0, 0);
        arrow_down(449, 162, down == 2 ? IC_COL_TEXT_PRESSED : IC_COL_TEXT);
    }
    if (back) {
        ic_ui_button(422, 226, 55, 43, IC_BTN_DARK, back == 2 ? IC_STATE_PRESSED : IC_STATE_NORMAL, 0, 0);
        back_mark(449, 247, back == 2 ? IC_COL_TEXT_PRESSED : IC_COL_TEXT);
    }
    ic_gfx_fill(479, 0, 1, 272, IC_COL_FRAME);
    ic_gfx_fill(0, 271, 480, 1, IC_COL_FRAME);
}

#define DLG_X 53u
#define DLG_Y 50u
#define DLG_W 374u
#define DLG_H 172u

void ic_ui_dialog(const char *text, const char *yes, const char *no, int focus)
{
    ic_gfx_dim(0, 0, W, 272, 0x87);
    ic_gfx_fill(DLG_X, DLG_Y, DLG_W, DLG_H, IC_COL_BG);
    ic_gfx_frame(DLG_X, DLG_Y, DLG_W, DLG_H, 0, IC_COL_DIALOG_FRAME);
    ic_gfx_frame(DLG_X + 1u, DLG_Y + 1u, DLG_W - 2u, DLG_H - 2u, 0, IC_COL_DIALOG_FRAME);
    /* the warning mark: an orange triangle with a white edge and a black "!" */
    ic_gfx_tri(90, 60, 66, 106, 114, 106, IC_COL_TEXT);
    ic_gfx_tri(90, 64, 69, 104, 111, 104, IC_COL_WARN);
    ic_gfx_fill(88, 75, 5, 19, IC_COL_BG);
    ic_gfx_fill(88, 97, 5, 5, IC_COL_BG);
    label(131, 73, text, 18, IC_COL_TEXT, IC_TEXT_LEFT);
    if (yes)
        ic_ui_button(175, 171, 115, 43, IC_BTN_DARK, focus == 0 ? IC_STATE_ON_TEAL : IC_STATE_NORMAL, yes, 0);
    if (no)
        ic_ui_button(300, 171, 115, 43, IC_BTN_DARK, focus == 1 ? IC_STATE_ON_TEAL : IC_STATE_NORMAL, no, 0);
}

int ic_ui_dialog_hit(uint32_t x, uint32_t y)
{
    if (y < 171u || y >= 214u)
        return 0;
    if (x >= 175u && x < 290u)
        return 1;
    if (x >= 300u && x < 415u)
        return 2;
    return 0;
}
