/* FT8 module: the list of FT8 / FT4 frequencies (MIT, plan B).
 * C:\IC-705\FT8FREQ.TXT on the card, one frequency a line:
 *     FT8 7041 40m JA
 *     FT4 7047.5 40m
 * mode (FT8 or FT4), the dial frequency in kHz (100 to FT8_FREQ_KHZ_MAX, up to 3 decimals), a name
 * (at most 10 characters, the rest of the line). Lines starting with '#' and blank lines are
 * skipped, as are lines that do not read. With no file on the card the module writes the default
 * list there (DEFAULT, below) so that it can be edited; with no card it uses DEFAULT as it is.
 * The list is only read: the module never changes the radio's frequency. ui.c shows
 * the name of the entry the dial is on and, with the setting auto_mode, switches FT8 / FT4 to the
 * entry's mode when the dial comes to it. Worker thread for ft8_freq_load (file calls); the rest
 * from any task (the table is filled before `count` is set). */
#include <stdint.h>
#include <string.h>
#include "ic705.h"
#include "ft8_shared.h"

static const char PATH[] = "C:\\IC-705\\FT8FREQ.TXT";

/* KANHAM2024 (JARL Kansai Ham Symposium) talk "新デジタルモード FT8 の活用術", 2024-07-14, pages 7-8:
 * the WSJT-X defaults and the frequencies in use for contacts within Japan (JA).
 * The Japanese band plan and Japanese use: another country has its own. One list for every radio: the
 * dial never comes to an entry the radio cannot receive. Check them before use: they change over time. */
static const char DEFAULT[] =
    "# mode, dial kHz, name (10 characters). JARL KANHAM2024 (2024-07-14); JA = within Japan\r\n"
    "FT8 1840 160m\r\n"
    "FT8 3573 80m\r\n"
    "FT8 3531 80m JA\r\n"
    "FT4 3568 80m\r\n"
    "FT4 3575 80m\r\n"
    "FT8 7074 40m\r\n"
    "FT8 7041 40m JA\r\n"
    "FT4 7047.5 40m\r\n"
    "FT8 10136 30m\r\n"
    "FT4 10140 30m\r\n"
    "FT8 14074 20m\r\n"
    "FT4 14080 20m\r\n"
    "FT8 18100 17m\r\n"
    "FT4 18104 17m\r\n"
    "FT8 21074 15m\r\n"
    "FT4 21140 15m\r\n"
    "FT8 24915 12m\r\n"
    "FT4 24919 12m\r\n"
    "FT8 28074 10m\r\n"
    "FT4 28180 10m\r\n"
    "FT8 50313 6m\r\n"
    "FT8 50323 6m DX\r\n"
    "FT8 50303 6m JA\r\n"
    "FT4 50318 6m\r\n"
    "FT8 144174 2m\r\n"
    "FT8 144460 2m JA\r\n"
    "FT4 144170 2m\r\n"
    "FT8 430510 70cm JA\r\n"
    "FT8 1296600 23cm JA\r\n";

static struct ft8_freq *table;             /* FT8_FREQ_MAX entries from the heap (the SD builds' module area is full) */
static volatile uint32_t count;            /* entries in table; set after they are filled */
static uint32_t auto_mode = 1;

/* one line (no line end) into e; 1 = an entry */
static int parse_line(const char *s, uint32_t n, struct ft8_freq *e)
{
    uint32_t i = 0;
    while (i < n && (s[i] == ' ' || s[i] == '\t'))
        i++;
    if (i + 3 > n || s[i] == '#')
        return 0;
    if (s[i] != 'F' || s[i + 1] != 'T' || (s[i + 2] != '8' && s[i + 2] != '4'))
        return 0;
    e->ft4 = s[i + 2] == '4';
    i += 3;
    if (i >= n || (s[i] != ' ' && s[i] != '\t'))
        return 0;
    while (i < n && (s[i] == ' ' || s[i] == '\t'))
        i++;
    uint32_t khz = 0, frac = 0, places = 0, digits = 0;
    while (i < n && s[i] >= '0' && s[i] <= '9') {
        khz = khz * 10u + (uint32_t)(s[i++] - '0');
        if (++digits > 7)                       /* 9999999 at most: khz itself cannot overflow */
            return 0;
    }
    if (!digits || khz > FT8_FREQ_KHZ_MAX)
        return 0;
    if (i < n && s[i] == '.') {
        i++;
        while (i < n && s[i] >= '0' && s[i] <= '9') {
            if (places == 3)
                return 0;                       /* 1 Hz is the finest */
            frac = frac * 10u + (uint32_t)(s[i++] - '0');
            places++;
        }
    }
    while (places < 3) {
        frac *= 10u;
        places++;
    }
    if (i < n && s[i] != ' ' && s[i] != '\t')
        return 0;
    e->hz = khz * 1000u + frac;
    if (e->hz < 100000u)
        return 0;
    while (i < n && (s[i] == ' ' || s[i] == '\t'))
        i++;
    uint32_t k = 0;
    while (i < n && k < sizeof e->name - 1u) {
        char c = s[i++];
        e->name[k++] = c >= 0x20 && c < 0x7F ? c : '?';
    }
    while (k && e->name[k - 1u] == ' ')
        k--;
    e->name[k] = 0;
    return 1;
}

uint32_t ft8_freq_parse(const char *text, uint32_t len, struct ft8_freq *out, uint32_t max)
{
    uint32_t n = 0, start = 0;
    for (uint32_t i = 0; i <= len && n < max; i++) {
        if (i == len || text[i] == '\n' || text[i] == '\r') {
            if (i > start && parse_line(text + start, i - start, &out[n]))
                n++;
            start = i + 1u;
        }
    }
    return n;
}

/* the entry nearest to hz within FT8_FREQ_NEAR Hz, or -1 */
int ft8_freq_find(const struct ft8_freq *t, uint32_t n, uint32_t hz)
{
    int best = -1;
    uint32_t bd = FT8_FREQ_NEAR + 1u;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t d = hz > t[i].hz ? hz - t[i].hz : t[i].hz - hz;
        if (d < bd) {
            bd = d;
            best = (int)i;
        }
    }
    return best;
}

/* worker: read the list (or write the default one); returns the entries in use */
uint32_t ft8_freq_load(void)
{
    static char *buf;                          /* one piece of the file: whole lines are taken from it */
    count = 0;
    if (!table)
        table = ic_alloc(FT8_FREQ_MAX * sizeof *table);
    if (!buf)
        buf = ic_alloc(FT8_FREQ_LINE_MAX);
    if (!table || !buf) {
        ic_log("ft8.freq_no_memory");
        return 0;
    }
    struct ft8_freq *t = table;
    uint32_t n = 0;
    auto_mode = ic_setting_int("auto_mode") ? 1u : 0u;
    int f = ic_file_open(PATH, 0);
    if (f >= 0) {
        uint32_t have = 0, skip = 0, eof = 0;  /* skip: in a line longer than buf (it is left out) */
        while (!eof && n < FT8_FREQ_MAX) {
            int r = ic_file_read(f, buf + have, FT8_FREQ_LINE_MAX - have);   /* reads can come back short */
            if (r <= 0) {
                eof = 1;
                buf[have] = '\n';               /* the last line may have no line end */
                have++;
            } else {
                have += (uint32_t)r;
            }
            uint32_t start = 0;
            for (uint32_t i = 0; i < have && n < FT8_FREQ_MAX; i++) {
                if (buf[i] != '\n' && buf[i] != '\r')
                    continue;
                if (!skip && i > start && parse_line(buf + start, i - start, &t[n]))
                    n++;
                skip = 0;
                start = i + 1u;
            }
            if (start == 0 && have == FT8_FREQ_LINE_MAX) {
                skip = 1;                       /* no line end in a whole piece */
                have = 0;
            } else {
                memmove(buf, buf + start, have - start);
                have -= start;
            }
        }
        ic_file_close(f);
        ic_log_u32("ft8.freq_file", n);
    } else {
        f = ic_file_open(PATH, 1);             /* no file: the default list, to be edited */
        if (f >= 0) {
            int w = ic_file_write(f, DEFAULT, (uint32_t)sizeof DEFAULT - 1u);
            ic_file_close(f);
            ic_log_u32("ft8.freq_default_written", w == (int)sizeof DEFAULT - 1 ? 1u : 0u);
        }
        n = ft8_freq_parse(DEFAULT, (uint32_t)sizeof DEFAULT - 1u, t, FT8_FREQ_MAX);
        ic_log_u32("ft8.freq_default", n);
    }
    count = n;
    return n;
}

/* the entry the dial is on: its index, or -1 */
int ft8_freq_at(uint32_t hz, const struct ft8_freq **e)
{
    uint32_t n = count;
    int i = ft8_freq_find(table, n, hz);
    if (e)
        *e = i >= 0 ? &table[i] : 0;
    return i;
}

int ft8_freq_auto_mode(void)
{
    return (int)auto_mode;
}
