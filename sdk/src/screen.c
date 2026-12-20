/* SDK: drawing on the firmware's own screen layer (VDC5 GR2, RGB565), for a
 * button or label that must look like the radio's own.
 * MIT, see sdk/LICENSE.
 * The layer's address and line length are read from the display controller
 * at every call (the firmware owns the layer and may move it). The firmware
 * draws into two buffers and switches the layer between them (seen in the
 * emulator: 0x208AE000 / 0x208EDC00), so every buffer seen so far is drawn
 * into; it also redraws its screen when it changes something, so whatever a
 * module draws here can disappear: draw it again while it should be seen. */
#include <stdint.h>
#include "ic705.h"

#define GR2 0xFCFF7700u
#define REG(a) (*(volatile uint32_t *)(a))

extern const uint8_t ic__font5x7[95][7];   /* ASCII 32..126 */

static uint32_t seen[2];                       /* the layer's buffers seen so far */
static uint32_t only;                          /* ic_screen_use(): draw into this buffer only */

void ic_screen_use(uint32_t buffer)
{
    only = buffer;
}

/* the buffer shown now (and remember it); 0 if the layer is not RGB565 480 wide */
static uint32_t shown(uint32_t *stride)
{
    uint32_t base = REG(GR2 + 0x0C), fmt = REG(GR2 + 0x1C) >> 28;
    *stride = REG(GR2 + 0x10) >> 16 & 0x7FFFu;
    if (!base || fmt != 0 || *stride < 960u)
        return 0;
    if (seen[0] != base && seen[1] != base) {
        if (!seen[0]) seen[0] = base; else seen[1] = base;
    }
    return base;
}

static uint16_t *row_in(uint32_t base, uint32_t stride, uint32_t y)
{
    return (uint16_t *)(base + y * stride);
}

void ic_screen_copy(uint32_t sx, uint32_t sy, uint32_t w, uint32_t h, uint32_t dx, uint32_t dy)
{
    uint32_t stride, src = shown(&stride);
    if (!src || w > 480u || h > 272u || sx > 480u - w || dx > 480u - w || sy > 272u - h || dy > 272u - h)
        return;
    uint32_t to[2] = { seen[0], seen[1] };
    if (only) {                                /* a buffer about to be shown: from and into it */
        src = only;
        to[0] = only;
        to[1] = 0;
    }
    for (int k = 0; k < 2; k++) {              /* from the shown buffer into every buffer */
        uint32_t d0 = to[k];
        if (!d0)
            continue;
        for (uint32_t j = 0; j < h; j++) {
            uint32_t a = sy + j, b = dy + j;
            if (dy > sy) {                     /* overlapping copy downwards: from the bottom */
                a = sy + h - 1u - j;
                b = dy + h - 1u - j;
            }
            uint16_t *s = row_in(src, stride, a), *d = row_in(d0, stride, b);
            for (uint32_t i = 0; i < w; i++)
                d[dx + i] = s[sx + i];
        }
    }
}

void ic_screen_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t rgb565)
{
    uint32_t stride;
    if (!shown(&stride) || w > 480u || h > 272u || x > 480u - w || y > 272u - h)
        return;
    uint32_t to[2] = { only ? only : seen[0], only ? 0 : seen[1] };
    for (int k = 0; k < 2; k++) {
        if (!to[k])
            continue;
        for (uint32_t j = 0; j < h; j++) {
            uint16_t *d = row_in(to[k], stride, y + j);
            for (uint32_t i = 0; i < w; i++)
                d[x + i] = rgb565;
        }
    }
}

/* text in the SDK's 5 x 7 font, `scale` times as large (1..4), in one
 * colour; the pixels between the strokes are left as they are */
uint32_t ic_screen_print(uint32_t x, uint32_t y, const char *s, uint32_t scale, uint16_t rgb565)
{
    if (scale < 1u || scale > 4u)
        return x;
    for (; *s; s++, x += 6u * scale) {
        int c = (uint8_t)*s;
        if (c < 32 || c > 126 || ic__font5x7[c - 32][0] == 0xFF)
            c = '?';
        const uint8_t *g = ic__font5x7[c - 32];
        for (uint32_t r = 0; r < 7; r++)
            for (uint32_t k = 0; k < 5; k++)
                if (g[r] & (0x10u >> k))
                    ic_screen_fill(x + scale * k, y + scale * r, scale, scale, rgb565);
    }
    return x;
}
