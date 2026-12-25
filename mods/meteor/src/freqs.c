/* METEOR: the lines of the frequency list (MIT; freqs.h). Pure C. */
#include "freqs.h"
#include "echo.h"

uint32_t meteor_parse_mhz(const char *s)
{
    uint32_t mhz = 0, frac = 0, digits = 0, any = 0;
    if (!s)
        return 0;
    while (*s == ' ')
        s++;
    while (*s >= '0' && *s <= '9') {
        mhz = mhz * 10u + (uint32_t)(*s++ - '0');
        any = 1;
        if (mhz > METEOR_MHZ_MAX)           /* too large for the Hz count (and before mhz itself overflows) */
            return 0;
    }
    if (*s == '.')
        for (s++; *s >= '0' && *s <= '9'; s++)
            if (digits < 6u) {
                frac = frac * 10u + (uint32_t)(*s - '0');
                digits++;
            }
    while (digits < 6u) {
        frac *= 10u;
        digits++;
    }
    return any && mhz > 0u ? mhz * 1000000u + frac : 0u;
}

int meteor_freq_line(const char *s, struct meteor_freq *f)
{
    char field[6][16];
    uint32_t n = 0, k = 0;
    for (; *s && *s != '\r' && *s != '\n'; s++) {
        if (*s == ',') {
            if (n < 6u)
                field[n][k < 15u ? k : 15u] = 0;
            n++;
            k = 0;
            continue;
        }
        if (n < 6u && k < 15u)
            field[n][k++] = *s;
    }
    if (n < 6u)
        field[n][k < 15u ? k : 15u] = 0;
    n++;
    if (n < 4u || field[0][0] == 0 || field[0][0] == '#')
        return 0;
    const uint32_t hz = meteor_parse_mhz(field[1]);
    if (!hz)
        return 0;
    for (k = 0; k < 13u && field[0][k]; k++)
        f->name[k] = field[0][k];
    f->name[k] = 0;
    f->dial_hz = hz;
    const char *m = field[2];
    f->mode = (uint8_t)(m[0] == 'L' ? 0 : m[0] == 'A' ? 2 : m[0] == 'C' ? 3 : m[0] == 'F' ? 5 : 1);
    f->kind = (uint8_t)(field[3][0] == 'W' ? ECHO_WIDE : ECHO_TONE);
    uint32_t tone = 0, thr = 0;
    for (const char *q = n > 4u ? field[4] : ""; *q >= '0' && *q <= '9'; q++)
        tone = tone * 10u + (uint32_t)(*q - '0');
    for (const char *q = n > 5u ? field[5] : ""; *q >= '0' && *q <= '9'; q++)
        thr = thr * 10u + (uint32_t)(*q - '0');
    f->tone = (uint16_t)(tone >= 300u && tone <= 2700u ? tone : 1000u);
    f->thr = (uint8_t)(thr >= 2u && thr <= 30u ? thr : f->kind == ECHO_WIDE ? 4u : 10u);
    return 1;
}
