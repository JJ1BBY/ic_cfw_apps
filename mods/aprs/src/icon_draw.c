/* SPDX-License-Identifier: MIT */
/* See icon_draw.h. Runs of one colour in a row are one fill (as ACARS draws its flags). */
#include "ic705.h"
#include "ic705_ui.h"
#include "icon_draw.h"
#include "aprs_icon.h"
#include "aprs_big.h"
#include "aprs_icons.h"
#ifdef APRS_ICON_FILE
const uint8_t (*aprs_icon_bits)[APRS_ICON_BYTES];   /* from APRS\ICONS.BIN (aprs.c); 0: circles */
uint32_t icon_bits_size(void)
{
    return (uint32_t)APRS_ICONS * APRS_ICON_BYTES;
}
#endif

void icon_draw(int cx, int cy, char table, char code)
{
    const int h = APRS_ICON_N / 2, x0 = cx - h, y0 = cy - h;
    int alt;
    char ov, s[2] = {0, 0};
#ifdef APRS_ICON_FILE
    const int i = table && aprs_icon_bits ? aprs_icon_find(table, code, &alt, &ov) : -1;
#else
    const int i = table ? aprs_icon_find(table, code, &alt, &ov) : -1;
#endif
    if (i < 0) {
        /* no picture: a circle, green for the primary table, purple for the alternate one */
        if (!table)
            alt = 0, ov = 0;
        else
            aprs_icon_find(table, code, &alt, &ov);
        ic_gfx_circle(cx, cy, h, alt ? 0xFF8040C0u : 0xFF20A040u, 1);
        ic_gfx_circle(cx, cy, h, 0xFF000000u, 0);
        s[0] = ov ? ov : (code >= 0x21 && code <= 0x7E ? code : '?');
        ic_gfx_text((uint32_t)(cx - 2), (uint32_t)(cy - 3), s, 1, IC_COL_TEXT);
        return;
    }
    const uint8_t *bits = aprs_icon_bits[i];
    for (int y = 0; y < APRS_ICON_N; y++) {
        int start = 0;
        uint32_t c0 = 4;
        for (int x = 0; x <= APRS_ICON_N; x++) {
            uint32_t c = 4;
            if (x < APRS_ICON_N) {
                const int k = y * APRS_ICON_N + x;
                c = (bits[k >> 2] >> ((k & 3) * 2)) & 3u;
            }
            if (c != c0) {
                if (c0 >= 1 && c0 <= 3)
                    ic_gfx_fill((uint32_t)(x0 + start), (uint32_t)(y0 + y), (uint32_t)(x - start), 1,
                                aprs_icon_palette[aprs_icon_colours[i][c0 - 1u] & 15u]);
                start = x;
                c0 = c;
            }
        }
    }
    if (ov) {
        s[0] = ov;
        ic_gfx_fill((uint32_t)(cx - 4), (uint32_t)(cy - 5), 9, 11, 0xFF000000u);
        ic_gfx_text((uint32_t)(cx - 2), (uint32_t)(cy - 3), s, 1, IC_COL_TEXT);
    }
}
