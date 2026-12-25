/* FT8's events on the SD card (2026-12-14, asked for by the owner, after
 * the radio showed "TX OFF" and nothing could tell why), MIT.
 * The SDK keeps every ic_log line (the resident part's and this module's) in
 * a ring of 2 KB in RAM (sdk/src/runtime.c, ic__log). The worker copies the
 * new lines from it, every few seconds, to C:\IC-705\FT8EVT.TXT (appended,
 * a time line before each piece). Lines that come every slot and say little
 * (candidates, slot numbers, the decoder's printf leftovers) are left out.
 * The file is opened and closed each time: the SDK has only two file slots.
 * If the file cannot be opened, the lines stay in the ring and the next try
 * writes them (what is pushed out of the ring meanwhile is counted as lost);
 * the error code goes into the ring too, so it is in the file once a write
 * works. At most SESSION_MAX bytes per start; the file is never cut, delete
 * it on the PC when it grows. Worker thread only. */
#include <stdint.h>
#include <string.h>
#include "ic705.h"
#include "ft8_shared.h"

#define RING_BYTES 2048u                 /* LOG_SIZE in sdk/src/runtime.c */
#define OUT_BYTES 512u
#define LINE_MAX 100u
#define SESSION_MAX (128u * 1024u)
#define EVERY (5u * 1600u)               /* ticks: 1600 a second */

extern struct { uint32_t magic, head; char data[RING_BYTES]; } ic__log;

static const char PATH[] = "C:\\IC-705\\FT8EVT.TXT";
static char *out;                         /* from the heap, at the start */
static uint32_t done, written, last_flush, n_out, full;
static int last_err;

static const char *const SKIP[] = { "ft8.candidates=", "ft8.slot=", "Block size", "Subblock size", "N_FFT" };

static char *num(char *p, uint32_t v, int digits)
{
    for (int i = digits - 1; i >= 0; i--) {
        p[i] = (char)('0' + v % 10u);
        v /= 10u;
    }
    return p + digits;
}

static int write_out(void)
{
    if (!n_out)
        return 1;
    int f = ic_file_open(PATH, 2);                 /* append */
    if (f < 0)
        f = ic_file_open(PATH, 1);                 /* the first time: make it */
    if (f < 0) {
        if (f != last_err)                         /* once per new error, not every try */
            ic_log_u32("ft8.evlog_open", (uint32_t)f);
        last_err = f;
        return 0;
    }
    last_err = 0;
    int w = ic_file_write(f, out, n_out);
    ic_file_close(f);
    written += n_out;
    n_out = 0;
    return w >= 0;
}

static void add(const char *s, uint32_t n)
{
    if (n_out + n > OUT_BYTES)
        n = OUT_BYTES - n_out;
    memcpy(out + n_out, s, n);
    n_out += n;
}

static void time_line(const char *what)
{
    struct ic_clock c;
    ic_clock(&c);
    char t[48], *p = t;
    *p++ = '[';
    p = num(p, c.year, 4);
    *p++ = '-';
    p = num(p, c.month, 2);
    *p++ = '-';
    p = num(p, c.day, 2);
    *p++ = ' ';
    p = num(p, c.hour, 2);
    *p++ = ':';
    p = num(p, c.min, 2);
    *p++ = ':';
    p = num(p, c.sec, 2);
    *p++ = ']';
    while (*what && p < t + sizeof t - 2)
        *p++ = *what++;
    *p++ = '\r';
    *p++ = '\n';
    add(t, (uint32_t)(p - t));
}

static int skipped(const char *line, uint32_t n)
{
    if (!n)                                        /* the decoder's printf leaves empty lines */
        return 1;
    for (uint32_t i = 0; i < sizeof SKIP / sizeof SKIP[0]; i++) {
        uint32_t k = (uint32_t)strlen(SKIP[i]);
        if (n >= k && memcmp(line, SKIP[i], k) == 0)
            return 1;
    }
    return 0;
}

/* copy the complete new lines; 0 = the file could not be written (try again later) */
static int flush(const char *what)
{
    if (!out || full || ic__log.magic != 0x474C4349u)
        return 1;
    uint32_t head = ic__log.head;
    if (head == done && !what)
        return 1;
    uint32_t from = done, lost = 0;
    if (head - from > RING_BYTES) {
        lost = head - RING_BYTES - from;
        from = head - RING_BYTES;
    }
    n_out = 0;
    time_line(what ? what : "");
    if (lost) {
        char t[32] = "(lost ", *p = t + 6;
        p = num(p, lost, 6);
        p = stpcpy(p, " bytes)\r\n");
        add(t, (uint32_t)(p - t));
    }
    char line[LINE_MAX + 2];
    uint32_t n = 0, end = from;                    /* end: after the last complete line */
    uint32_t taken = from;                         /* after the last line put into out */
    for (uint32_t i = from; i != head; i++) {
        char ch = ic__log.data[i % RING_BYTES];
        if (ch != '\n') {
            if (n < LINE_MAX)
                line[n++] = ch;
            continue;
        }
        end = i + 1;
        if (!skipped(line, n)) {
            if (n_out + n + 2 > OUT_BYTES) {
                if (!write_out())
                    return 0;                      /* the next try starts after what was written */
                done = taken;
            }
            line[n] = '\r';
            line[n + 1] = '\n';
            add(line, n + 2);
            taken = end;
        }
        n = 0;
    }
    if (!write_out())
        return 0;
    done = end;
    if (written >= SESSION_MAX) {
        full = 1;
        n_out = 0;
        static const char msg[] = "(FT8EVT.TXT: the limit for one start reached)\r\n";
        add(msg, sizeof msg - 1);
        write_out();
    }
    return 1;
}

/* the worker's start: the ring as it is now (the loader's lines too) */
void ft8_evlog_start(void)
{
    out = ic_alloc(OUT_BYTES);
    uint32_t head = ic__log.head;
    done = head > RING_BYTES ? head - RING_BYTES : 0;
    last_flush = ic_tick_count();
    flush(" FT8 start");
}

/* the worker's loop: every few seconds (now = 1: at once, e.g. before the thread ends) */
void ft8_evlog_poll(int now)
{
    if (!now && ic_tick_count() - last_flush < EVERY)
        return;
    last_flush = ic_tick_count();
    flush(0);
}
