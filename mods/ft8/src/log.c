/* FT8 QSO log on the SD card, ADIF 3, MIT.
 * C:\IC-705\FT8LOG.ADI: a header when the file is made, then one record per
 * QSO, appended. At start the file is read once and the calls in it go into
 * the "worked" list, so "new station" survives a power cycle. Worker thread
 * only (the file calls wait for the card).
 * Times: the radio's clock is local time; `utc_offset` (hours) turns it into
 * UTC for QSO_DATE / TIME_ON, as ADIF wants. */
#include <stdint.h>
#include <string.h>
#include "ic705.h"
#include "ft8_shared.h"

#define REC_BYTES 320u                 /* one ADIF record */
#define BUF_BYTES 512u                 /* reading the log back */
static char *rec, *buf;                 /* from the heap (ft8_log_load, worker start) */

static int buffers(void)                 /* once, from the heap */
{
    if (!rec)
        rec = ic_alloc(REC_BYTES);
    if (!buf)
        buf = ic_alloc(BUF_BYTES);
    return rec && buf;
}

static const char PATH[] = "C:\\IC-705\\FT8LOG.ADI";

static char *put_n(char *p, uint32_t v, int digits)
{
    for (int i = digits - 1; i >= 0; i--) {
        p[i] = (char)('0' + v % 10u);
        v /= 10u;
    }
    p[digits] = 0;
    return p + digits;
}

static char *field(char *p, const char *name, const char *value)
{
    uint32_t n = (uint32_t)strlen(value);
    if (!n)
        return p;
    *p++ = '<';
    p = stpcpy(p, name);
    *p++ = ':';
    char t[4];
    int k = 0;
    do { t[k++] = (char)('0' + n % 10u); n /= 10u; } while (n);
    while (k) *p++ = t[--k];
    *p++ = '>';
    p = stpcpy(p, value);
    *p++ = ' ';
    *p = 0;
    return p;
}

static int leap(uint32_t y) { return (y % 4u == 0 && y % 100u != 0) || y % 400u == 0; }

static uint32_t mdays(uint32_t y, uint32_t m)
{
    static const uint8_t d[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return m == 2u && leap(y) ? 29u : d[(m - 1u) % 12u];
}

/* local clock -> UTC (whole hours) */
void ft8_log_utc(const struct ic_clock *local, struct ic_clock *u)
{
    *u = *local;
    int h = (int)local->hour - ft8_cfg.utc_offset;
    if (u->month < 1 || u->month > 12 || u->day < 1)
        return;                                  /* clock not set: leave as is */
    if (h < 0) {
        h += 24;
        if (u->day > 1) {
            u->day--;
        } else {
            if (u->month > 1) u->month--; else { u->month = 12; u->year--; }
            u->day = (uint8_t)mdays(u->year, u->month);
        }
    } else if (h >= 24) {
        h -= 24;
        if (u->day < mdays(u->year, u->month)) {
            u->day++;
        } else {
            u->day = 1;
            if (u->month < 12) u->month++; else { u->month = 1; u->year++; }
        }
    }
    u->hour = (uint8_t)h;
}

static const char *band(uint32_t hz)
{
    static const struct { uint32_t lo, hi; const char *name; } b[] = {
        { 1800000, 2000000, "160m" }, { 3500000, 4000000, "80m" }, { 5000000, 5500000, "60m" },
        { 7000000, 7300000, "40m" }, { 10100000, 10150000, "30m" }, { 14000000, 14350000, "20m" },
        { 18068000, 18168000, "17m" }, { 21000000, 21450000, "15m" }, { 24890000, 24990000, "12m" },
        { 28000000, 29700000, "10m" }, { 50000000, 54000000, "6m" }, { 144000000, 148000000, "2m" },
        { 430000000, 440000000, "70cm" },
    };
    for (unsigned i = 0; i < sizeof b / sizeof b[0]; i++)
        if (hz >= b[i].lo && hz <= b[i].hi)
            return b[i].name;
    return "";
}

/* one QSO; 1 = written */
int ft8_log_qso(const struct ft8_log_entry *e)
{
    if (!ft8_cfg.log)
        return 0;
    if (!buffers())
        return 0;
    char date[9], time[7], freq[16];
    struct ic_clock u;
    ft8_log_utc(&e->start, &u);
    char *q = put_n(date, u.year, 4); q = put_n(q, u.month, 2); put_n(q, u.day, 2);
    q = put_n(time, u.hour, 2); q = put_n(q, u.min, 2); put_n(q, u.sec, 2);
    /* the dial frequency plus the audio offset, in MHz with 6 decimals */
    uint32_t hz = e->dial_hz + e->audio_hz;
    q = freq;
    uint32_t mhz = hz / 1000000u;
    char t[5]; int k = 0;
    do { t[k++] = (char)('0' + mhz % 10u); mhz /= 10u; } while (mhz);
    while (k) *q++ = t[--k];
    *q++ = '.';
    put_n(q, hz % 1000000u, 6);
    char *p = rec;
    p = field(p, "CALL", e->call);
    p = field(p, "GRIDSQUARE", e->grid);
    if (e->ft4) {                                 /* ADIF: FT4 is a submode of MFSK */
        p = field(p, "MODE", "MFSK");
        p = field(p, "SUBMODE", "FT4");
    } else {
        p = field(p, "MODE", "FT8");
    }
    p = field(p, "QSO_DATE", date);
    p = field(p, "TIME_ON", time);
    if (e->dial_hz) {
        p = field(p, "FREQ", freq);
        p = field(p, "BAND", band(hz));
    }
    p = field(p, "RST_SENT", e->sent);
    p = field(p, "RST_RCVD", e->rcvd);
    p = field(p, "STATION_CALLSIGN", ft8_cfg.mycall);
    p = field(p, "MY_GRIDSQUARE", ft8_cfg.mygrid);
    p = stpcpy(p, "<EOR>\r\n");
    int f = ic_file_open(PATH, 2);              /* append */
    if (f < 0) {                                 /* no file yet: make it with a header */
        f = ic_file_open(PATH, 1);
        if (f < 0) {
            ic_log_u32("ft8.log_open_failed", (uint32_t)-f);
            return 0;
        }
        static const char head[] = "IC-705 FT8 module log\r\n<ADIF_VER:5>3.1.4 <PROGRAMID:12>IC705-FT8MOD <EOH>\r\n";
        ic_file_write(f, head, sizeof head - 1);
    }
    uint32_t n = (uint32_t)(p - rec);
    int w = ic_file_write(f, rec, n);
    int c = ic_file_close(f);
    ic_log_u32("ft8.log_written", (uint32_t)(w == (int)n && c == 0));
    return w == (int)n && c == 0;
}

/* worker start: the calls already in the log count as worked */
void ft8_log_load(void)
{
    if (!ft8_cfg.log)
        return;
    if (!buffers())
        return;
    int f = ic_file_open(PATH, 0);
    if (f < 0)
        return;
    char call[12];
    uint32_t keep = 0, count = 0;
    for (;;) {
        int n = ic_file_read(f, buf + keep, BUF_BYTES - 1u - keep);
        if (n <= 0)
            break;
        uint32_t len = keep + (uint32_t)n;
        buf[len] = 0;
        /* "<CALL:n>" tags. `done`: end of the last tag taken; a tag cut by
         * the end of the buffer is kept for the next read */
        uint32_t i = 0, done = 0, cut = len;
        for (; i + 8u <= len; i++) {
            if (buf[i] != '<' || (buf[i + 1] | 0x20) != 'c' || (buf[i + 2] | 0x20) != 'a'
                || (buf[i + 3] | 0x20) != 'l' || (buf[i + 4] | 0x20) != 'l' || buf[i + 5] != ':')
                continue;
            uint32_t j = i + 6, v = 0;
            /* at most 2 digits: a callsign's length. (A damaged file's longer number was taken as it
             * was: one that wraps around 2^32 sent i back before this tag, the same tag again for
             * ever; a large one threw the following records away.) */
            while (j < len && j < i + 8u && buf[j] >= '0' && buf[j] <= '9') v = v * 10u + (uint32_t)(buf[j++] - '0');
            if (j >= len) {
                cut = i;                         /* incomplete */
                break;
            }
            if (buf[j] != '>' || v == 0 || v >= sizeof call)
                continue;                        /* not a callsign: passed over */
            if (j + 1u + v > len) {
                cut = i;                         /* incomplete */
                break;
            }
            memcpy(call, buf + j + 1, v);
            call[v] = 0;
            ft8_qso_worked_add(call);
            count++;
            i = j + v;
            done = i + 1u;
        }
        uint32_t from = cut < len ? cut : (len > 16u ? len - 16u : 0u);
        if (from < done)
            from = done;
        if (from == 0 && len >= BUF_BYTES - 1u)
            from = len;                          /* nothing usable in a full buffer */
        keep = len - from;
        memmove(buf, buf + from, keep);
    }
    ic_file_close(f);
    ic_log_u32("ft8.log_calls", count);
}
