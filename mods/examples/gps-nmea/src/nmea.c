/* Example: the GPS receiver's sentences through the hook "gps.nmea" (MIT).
 * The bytes are joined into lines; a line whose checksum is right counts as a
 * sentence; from an RMC with status A the speed (knots) and course (degrees)
 * are kept in tenths. The emulator tests read the variables. */
#include <stdint.h>
#include "ic705.h"

char line[100];                      /* the sentence being joined */
uint32_t len, overlong;              /* its length; lines too long for it */
uint32_t bytes, calls;               /* everything the hook passed */
uint32_t sentences, bad_sum, rmc;    /* sentences whose checksum is right / wrong; RMC among the right ones */
uint32_t partial;                    /* lines without their start (the hook began in the middle of one) */
int32_t speed_kn10 = -1, course10 = -1;  /* the last RMC with a fix, in tenths; -1 none yet */
char last_rmc[100];                  /* that RMC's text (for the tests) */

static int hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* a decimal like "12.3" or "045.67" in tenths; -1 if empty or not a number */
static int32_t tenths(const char *p)
{
    int32_t v = 0, frac = -1;
    if (*p == ',' || *p == '*' || !*p)
        return -1;
    for (; *p && *p != ',' && *p != '*'; p++) {
        if (*p == '.') { if (frac >= 0) return -1; frac = 0; continue; }
        if (*p < '0' || *p > '9') return -1;
        if (frac < 0) v = v * 10 + (*p - '0');
        else if (frac++ == 0) v = v * 10 + (*p - '0');
    }
    return frac <= 0 ? v * 10 : v;
}

static void sentence(void)
{
    /* "$....*hh" (the CR, LF already cut off) */
    if (line[0] != '$')
        { partial++; return; }
    if (len < 4 || line[len - 3] != '*')
        { bad_sum++; return; }
    uint32_t sum = 0;
    for (uint32_t i = 1; i < len - 3; i++)
        sum ^= (uint8_t)line[i];
    int h = hex(line[len - 2]), l = hex(line[len - 1]);
    if (h < 0 || l < 0 || sum != (uint32_t)(h * 16 + l))
        { bad_sum++; return; }
    sentences++;
    if (!(line[3] == 'R' && line[4] == 'M' && line[5] == 'C'))
        return;
    rmc++;
    /* fields: 1 time, 2 status, 3-6 position, 7 speed (knots), 8 course */
    const char *f[9];
    uint32_t n = 0;
    for (uint32_t i = 0; i < len && n < 9; i++)
        if (line[i] == ',')
            f[n++] = line + i + 1;
    if (n < 9 || *f[1] != 'A')
        return;
    speed_kn10 = tenths(f[6]);
    course10 = tenths(f[7]);
    for (uint32_t i = 0; i <= len; i++)
        last_rmc[i] = line[i];
}

void on_nmea(const char *p, uint32_t n)
{
    calls++;
    bytes += n;
    for (uint32_t i = 0; i < n; i++) {
        char c = p[i];
        if (c == '$')
            len = 0;                                  /* a new sentence starts */
        if (c == '\r')
            continue;
        if (c == '\n') {
            line[len] = 0;
            if (len)
                sentence();
            len = 0;
            continue;
        }
        if (len < sizeof line - 1)
            line[len++] = c;
        else
            overlong++, len = 0;
    }
}
