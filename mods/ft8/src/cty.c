/* FT8 module: the country of a callsign (MIT), from CTY.BIN
 * (tools/ft8cty/make.py: the layout and the same rule in Python; the host
 * test tests/test_ft8_cty.py compares the two).
 * The records are sorted by key, so the keys that start with the first L
 * characters of the callsign are one range, inside the range for L - 1: the
 * range is narrowed one character at a time (two binary searches each), and
 * the key equal to those L characters, if there, is the range's first record.
 * The longest alias prefix found wins; a full-callsign record ('=' in
 * cty.dat) wins over prefixes when it equals the whole callsign.
 * The ranges for the first one and two characters come from the table's
 * index (two small reads) instead of a search over all records.
 * Records are read in blocks of 32 (512 bytes), one block kept.
 * Nothing read from the file is trusted: the header's places are checked when
 * the table is opened (they must lie in the file in make.py's order, and the
 * index's last number must be the record count: a file cut short fails
 * here), the index's numbers and every record number
 * against the record count, an entity number against the entity count; a
 * name is cut at the first byte that is not a printable ASCII character. A
 * damaged file gives "no country" (and c->err), never a read outside blk. */
#include <string.h>
#include "cty.h"

#define KEY 12u
#define REC 16u
#define PER (sizeof ((struct cty *)0)->blk / REC)
#define HEAD 40u
#define INDEX_LAST (44u * 45u)                  /* the index has this many numbers and one more */
#define OFF_MAX 0x4000000u                      /* 64 MB: far more than a table; keeps the sums below 2^32 */

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

int cty_open(struct cty *c, cty_read_t read, void *ctx)
{
    uint8_t h[40];
    memset(c, 0, sizeof *c);
    c->read = read;
    c->ctx = ctx;
    c->blk_at = ~0u;
    if (read(ctx, 0, h, sizeof h) || memcmp(h, "CTY2", 4) || (h[6] | h[7] << 8) != REC)
        return 0;
    c->n_ent = h[4] | h[5] << 8;
    c->n_rec = le32(h + 8);
    c->e_off = le32(h + 12);
    c->r_off = le32(h + 16);
    c->i_off = le32(h + 20);
    if (c->n_rec > OFF_MAX / REC || c->e_off < HEAD || c->e_off > OFF_MAX || c->r_off > OFF_MAX || c->i_off > OFF_MAX
        || c->r_off < c->e_off + c->n_ent * CTY_NAME || c->i_off < c->r_off + c->n_rec * REC)
        return 0;
    if (read(ctx, c->i_off + 4u * INDEX_LAST, h, 4) || le32(h) != c->n_rec)
        return 0;                                    /* cut short, or not what make.py wrote */
    c->ok = 1;
    /* the flags block after the index, if the file has one (make.py flag_trailer): 16 x 11 only */
    uint32_t at = c->i_off + 4u * (INDEX_LAST + 1u);
    uint8_t f[8];
    if (!read(ctx, at, f, 8) && !memcmp(f, "FLG2", 4) && f[5] == CTY_FLAG_W && f[6] == CTY_FLAG_H
        && !read(ctx, at + 8u, c->pal, sizeof c->pal)) {
        c->f_n = f[4];
        c->f_off = at;
    }
    return 1;
}

int cty_flag(struct cty *c, uint32_t ent, uint8_t out[CTY_FLAG_BYTES])
{
    uint8_t i;
    if (!c->ok || !c->f_off || ent >= c->n_ent)
        return 0;
    uint32_t idx = c->f_off + 8u + sizeof c->pal;
    if (c->read(c->ctx, idx + ent, &i, 1) || i >= c->f_n
        || c->read(c->ctx, idx + ((c->n_ent + 3u) & ~3u) + i * CTY_FLAG_BYTES, out, CTY_FLAG_BYTES))
        return 0;                                    /* no flag, or a read failed (shown without one) */
    return i + 1;
}

static const uint8_t *rec(struct cty *c, uint32_t i)
{
    uint32_t at = i - i % PER;
    if (i >= c->n_rec) {
        c->err = 1;
        return 0;
    }
    if (c->blk_at != at) {
        uint32_t n = c->n_rec - at < PER ? c->n_rec - at : PER;
        c->blk_at = ~0u;
        if (c->read(c->ctx, c->r_off + at * REC, c->blk, n * REC)) {
            c->err = 1;
            return 0;
        }
        c->blk_at = at;
        c->reads++;
    }
    return c->blk + (i - at) * REC;
}

/* the longest alias prefix that starts s (*best) and the full-callsign record equal to s (*exact) */
static int walk(struct cty *c, const char *s, uint32_t n, uint32_t *best, uint32_t *exact)
{
    uint32_t lo = 0, hi = c->n_rec;
    *best = *exact = CTY_NONE;
    for (uint32_t len = 1; len <= n && len <= KEY; len++) {
        uint32_t a = lo, b = hi;
        if (len <= 2u) {                             /* from the index: (c0, any) and (c0, c1) */
            uint8_t e[8];
            uint32_t c0 = (uint8_t)s[0], c1 = (uint8_t)s[1], i0, i1;
            if (c0 < 47u || c0 > 90u || (len == 2u && (c1 < 47u || c1 > 90u)))
                break;
            i0 = (c0 - 47u) * 45u + (len == 2u ? c1 - 46u : 0u);
            i1 = len == 2u ? i0 + 1u : (c0 - 46u) * 45u;
            if (c->read(c->ctx, c->i_off + 4u * i0, e, 4) || c->read(c->ctx, c->i_off + 4u * i1, e + 4, 4)) {
                c->err = 1;
                return 0;
            }
            c->reads += 2u;
            lo = le32(e);
            hi = le32(e + 4);
            if (lo > hi || hi > c->n_rec) {          /* a damaged index */
                c->err = 1;
                return 0;
            }
            a = b = hi;                              /* the two searches below have nothing to do */
        }
        if (len > 2u) {
            a = lo;
            b = hi;
        }
        while (a < b) {                              /* the first record whose key's start is >= s[0..len) */
            uint32_t m = a + (b - a) / 2u;
            const uint8_t *r = rec(c, m);
            if (!r)
                return 0;
            if (memcmp(r, s, len) < 0)
                a = m + 1u;
            else
                b = m;
        }
        if (len > 2u)
            lo = a;
        b = hi;
        while (a < b) {                              /* the first whose key's start is > s[0..len) */
            uint32_t m = a + (b - a) / 2u;
            const uint8_t *r = rec(c, m);
            if (!r)
                return 0;
            if (memcmp(r, s, len) <= 0)
                a = m + 1u;
            else
                b = m;
        }
        hi = a;
        if (lo >= hi)
            break;
        for (uint32_t i = lo; i < hi && i < lo + 2u; i++) {   /* the key s[0..len) itself: prefix, then full */
            const uint8_t *r = rec(c, i);
            if (!r)
                return 0;
            if (len < KEY && r[len])
                break;                               /* a longer key */
            uint32_t ent = r[14] | r[15] << 8;
            if (r[12] == 0)
                *best = ent;
            else if (len == n)
                *exact = ent;
        }
    }
    return 1;
}

static int suffix(const char *b, uint32_t n)
{
    static const char *const list[] = { "P", "M", "MM", "AM", "QRP", "A", "B", "R", "LH" };
    if (n == 1 && b[0] >= '0' && b[0] <= '9')
        return 1;
    for (uint32_t i = 0; i < sizeof list / sizeof list[0]; i++)
        if (strlen(list[i]) == n && !memcmp(list[i], b, n))
            return 1;
    return 0;
}

uint32_t cty_lookup(struct cty *c, const char *call)
{
    char s[KEY + 1];
    uint32_t n = 0, best, exact;
    if (!c->ok || !call[0] || call[0] == '<')
        return CTY_NONE;
    for (; call[n]; n++) {
        if (n >= KEY)
            return CTY_NONE;
        s[n] = call[n] >= 'a' && call[n] <= 'z' ? (char)(call[n] - 32) : call[n];
    }
    s[n] = 0;
    if (!walk(c, s, n, &best, &exact))
        return CTY_NONE;
    if (exact != CTY_NONE)
        return exact;
    const char *slash = memchr(s, '/', n);
    if (!slash)
        return best;
    /* A/B: a known suffix is dropped; otherwise the shorter part is the prefix (the first if equal) */
    uint32_t na = (uint32_t)(slash - s), nb = 0;
    const char *b = slash + 1;
    while (b[nb] && b[nb] != '/')
        nb++;
    const char *part = s;
    uint32_t np = na;
    if (nb && !suffix(b, nb) && (!na || nb < na)) {
        part = b;
        np = nb;
    }
    if (!np || !walk(c, part, np, &best, &exact))
        return CTY_NONE;
    return best;
}

int cty_name(struct cty *c, uint32_t ent, char out[CTY_NAME])
{
    out[0] = 0;
    if (!c->ok || ent >= c->n_ent)
        return 0;
    if (c->read(c->ctx, c->e_off + ent * CTY_NAME, out, CTY_NAME)) {
        out[0] = 0;                                  /* a read that failed half way may have written */
        c->err = 1;
        return 0;
    }
    out[CTY_NAME - 1] = 0;
    for (char *p = out; *p; p++)
        if ((unsigned char)*p < 0x20u || (unsigned char)*p > 0x7Eu) {                /* not a name make.py wrote: shown up to here */
            *p = 0;
            break;
        }
    return out[0] != 0;
}

static int is_grid(const char *w, uint32_t n)
{
    return n == 4 && w[0] >= 'A' && w[0] <= 'R' && w[1] >= 'A' && w[1] <= 'R'
        && w[2] >= '0' && w[2] <= '9' && w[3] >= '0' && w[3] <= '9';
}

int cty_cq_call(const char *t, char out[12])
{
    const char *w[4];
    uint32_t len[4], n = 0;
    out[0] = 0;
    if (strncmp(t, "CQ ", 3))
        return 0;
    for (t += 3; *t && n < 4; ) {
        while (*t == ' ')
            t++;
        if (!*t)
            break;
        w[n] = t;
        while (*t && *t != ' ')
            t++;
        len[n] = (uint32_t)(t - w[n]);
        n++;
    }
    /* CQ CALL [GRID]; CQ WORD CALL [GRID]: the call is the word before the grid, else the last word */
    if (!n)
        return 0;
    uint32_t k = n - 1u;
    if (k && is_grid(w[k], len[k]))
        k--;
    if (k > 1u)
        k = 1u;
    if (len[k] > 11u || w[k][0] == '<')
        return 0;
    memcpy(out, w[k], len[k]);
    out[len[k]] = 0;
    return 1;
}
