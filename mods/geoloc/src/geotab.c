/* geotab.c — table reference implementation, see geotab.h.
 *
 * Matches tools/geodata/lookup.py exactly:
 *   - quadtree descent with the same integer cell math
 *     (Y = lat_e7 * 120 * 2^D / 10^7; Python uses Fraction(str(lat)))
 *   - the same great-circle distance/bearing in double precision
 *   - the same even-odd polygon test with the same float intersections
 * Plain C99, no SDK, no stdio: the same object file runs on the PC and,
 * from D-2, on the radio behind ic_file_* callbacks.
 *
 * (MIT, ours)
 */
#include <math.h>
#include <string.h>

#include "geotab.h"

enum { F_MUNIQT, F_MUNI, F_TOWNQT, F_TOWN, F_SOTA, F_POTA, F_SOTAZONE, F_POTAZONE, F_N };

static const char *const KNAME[F_N] = {
    "muniqt.bin", "muni.bin", "townqt.bin", "town.bin",
    "sota.bin", "pota.bin", "sotazone.bin", "potazone.bin",
};
static const unsigned char KIND[F_N] = { 1, 2, 1, 3, 4, 5, 6, 7 };
static const unsigned char DEPTH[F_N] = { 5, 0, 3, 0, 0, 0, 0, 0 };
/* the record size the code below reads with (0: the zone files, whose
 * records have no one size); another size is another format */
static const unsigned short RECSIZE[F_N] = { 8, 264, 8, 40, 56, 56, 0, 0 };

struct dir_ent { unsigned key, first, count; };

/* --- file access ------------------------------------------------------ */

static int make_path(char *p, unsigned cap, const char *dir, const char *name)
{
    unsigned i = 0;
    const char *s;
    for (s = dir; *s; s++) { if (i + 2 >= cap) return -1; p[i++] = *s; }
    p[i++] = '/';
    for (s = name; *s; s++) { if (i + 1 >= cap) return -1; p[i++] = *s; }
    p[i] = '\0';
    return 0;
}

/* Read exactly len bytes at absolute offset off, looping over short reads
 * (the PC callbacks return everything at once; the radio ones may not). */
static int rd(struct geotab *t, int f, void *buf, unsigned len, unsigned long off)
{
    unsigned long got = 0;
    if (t->file->seek(f, off, t->file->ctx) != 0)
        return GEOTAB_ERR_IO;
    while (got < len) {
        int n = t->file->read(f, (char *)buf + got, (unsigned)(len - got), t->file->ctx);
        if (n <= 0)
            return GEOTAB_ERR_IO;
        got += (unsigned long)n;
    }
    return GEOTAB_OK;
}

static int load_hdr(struct geotab *t, int i)
{
    unsigned char b[64];
    if (rd(t, i, b, 64, 0) != GEOTAB_OK)
        return GEOTAB_ERR_IO;
    memcpy(&t->h[i], b, sizeof t->h[i]);
    if (memcmp(t->h[i].magic, "IC7GEO", 6) != 0 || t->h[i].ver != 1)
        return GEOTAB_ERR_BAD_HEADER;
    if (t->h[i].kind != KIND[i] || t->h[i].depth != DEPTH[i])
        return GEOTAB_ERR_BAD_HEADER;
    if (RECSIZE[i] && t->h[i].recsize != RECSIZE[i])
        return GEOTAB_ERR_BAD_HEADER;
    return GEOTAB_OK;
}

/* --- little-endian access (records are '<' packed) -------------------- */

static unsigned u32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) |
           ((unsigned long)p[3] << 24);
}

static unsigned long long u64(const unsigned char *p)
{
    return (unsigned long long)u32(p) | ((unsigned long long)u32(p + 4) << 32);
}

static long long i32ll(const unsigned char *p)
{
    /* assemble a 32-bit signed value; do not use a union here (a
     * `long long` is 8 bytes on every target we care about, and an
     * unfilled half would be stack garbage) */
    return (long long)(int)((unsigned)p[0] | ((unsigned)p[1] << 8) |
                             ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24));
}

static unsigned u16(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

/* Copy a fixed-size char field of a table record into a buffer,
 * NUL-terminating (records are NUL-padded; this is a guard). */
static void copy_field(char *dst, unsigned cap, const unsigned char *src, unsigned len)
{
    unsigned n = 0;
    while (n + 1 < cap && n < len && src[n])
    {
        char c = (char)src[n];
        dst[n] = c;
        n++;
    }
    dst[n] = '\0';
}

/* Read a string from a file's aux (string pool), NUL-terminating. */
static int rd_pool(struct geotab *t, int f, char *buf, unsigned cap, unsigned off,
                   unsigned len)
{
    if (len >= cap)
        len = cap - 1; /* observed names are far shorter; guard anyway */
    if (rd(t, f, buf, len, off) != GEOTAB_OK)
        return GEOTAB_ERR_IO;
    buf[len] = '\0';
    return GEOTAB_OK;
}

/* --- the small (first-mesh) directories, in RAM ----------------------- */

static struct dir_ent *dir_at(struct geotab *t, int f)
{
    struct dir_ent *d = (struct dir_ent *)(t->mem + GEOTAB_SCRATCH);
    return d + (f == F_TOWNQT ? (ptrdiff_t)t->h[F_MUNIQT].ndir : 0);
}

static int dir_find(struct geotab *t, int f, unsigned key, unsigned *first,
                    unsigned *count)
{
    const struct dir_ent *d = dir_at(t, f);
    unsigned n = t->h[f].ndir, lo = 0, hi = n;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (d[mid].key < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < n && d[lo].key == key) {
        *first = d[lo].first;
        *count = d[lo].count;
        return GEOTAB_OK;
    }
    return GEOTAB_ERR_TABLE;
}

/* A directory entry's run [first, first + count) must lie inside the n
 * things it points into; a damaged entry is an error, not a read of
 * whatever follows (or of the whole file, entry by entry). */
static int run_ok(unsigned first, unsigned count, unsigned n)
{
    return count <= n && first <= n - count;
}

/* --- quadtree (muniqt / townqt) --------------------------------------- */

/* Binary search the 8-byte records [first, first+count) by their code
 * (lookup.py _QuadTreeFile._bsearch). Returns the record index, -1 for a
 * miss, -2 for I/O trouble. */
static long long qt_bsearch(struct geotab *t, int f, unsigned first, unsigned count,
                            unsigned code)
{
    unsigned lo = first, hi = first + count;
    unsigned char b[8];
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (rd(t, f, b, 8, t->h[f].recoff + 8ULL * mid) != GEOTAB_OK)
            return -2;
        if (u32(b) < code)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < first + count) {
        if (rd(t, f, b, 8, t->h[f].recoff + 8ULL * lo) != GEOTAB_OK)
            return -2;
        if (u32(b) == code)
            return (long long)lo;
    }
    return -1;
}

/* Binary search muni.bin (records sorted by code) for the muni code
 * (lookup.py MuniFile.get). Returns the record index or -1. */
static long long muni_bsearch(struct geotab *t, unsigned code)
{
    unsigned lo = 0, hi = t->h[F_MUNI].nrec, k;
    unsigned char b[4];
    while (lo < hi)
    {
        unsigned mid = lo + (hi - lo) / 2;
        if (rd(t, F_MUNI, b, 4, t->h[F_MUNI].recoff +
               (unsigned long long)t->h[F_MUNI].recsize * mid) != GEOTAB_OK)
            return -2;
        k = u32(b);
        if (k < code)
            lo = mid + 1;
        else if (k > code)
            hi = mid;
        else
            return (long long)mid;
    }
    return -1;
}

/* Descend from the 3rd-mesh record for the leaf cell (sy, sx). Returns the
 * leaf value; *level is the number of nodes descended (== depth means the
 * finest cell, lookup.py muni_edge). */
static int qt_lookup(struct geotab *t, int f, const char *name, unsigned m1,
                    unsigned code, long long sy, long long sx, unsigned long *val,
                    int *level)
{
    int D = (int)t->h[f].depth;
    unsigned first, count;
    long long i;
    unsigned v32;

    *val = 0;
    *level = 0;
    if (dir_find(t, f, m1, &first, &count) != GEOTAB_OK)
        return GEOTAB_OK; /* no such 3rd mesh: empty cell (lookup.py: 0, 0) */
    if (!run_ok(first, count, t->h[f].nrec))
        return GEOTAB_ERR_TABLE;
    i = qt_bsearch(t, f, first, count, code);
    if (i < 0)
        return i == -2 ? GEOTAB_ERR_IO : GEOTAB_OK; /* -1: miss = empty */
    if (rd(t, f, &v32, 4, t->h[f].recoff + 8ULL * (unsigned)i + 4) != GEOTAB_OK)
        return GEOTAB_ERR_IO;
    *val = v32;
    *level = 0;
    while (*val & 0x80000000UL) {
        unsigned long n = *val & 0x7FFFFFFFUL;
        int bit = D - 1 - *level;
        /* a damaged tree: deeper than its depth (nodes that point at each
         * other never end), or a node that is not in the file */
        if (bit < 0 || n >= t->h[f].naux)
            return GEOTAB_ERR_TABLE;
        unsigned child = ((unsigned)((sy >> bit) & 1)) * 2 +
                         ((unsigned)((sx >> bit) & 1));
        if (rd(t, f, &v32, 4, t->h[f].auxoff + 16ULL * n + 4ULL * child) != GEOTAB_OK)
            return GEOTAB_ERR_IO;
        *val = v32;
        (*level)++;
    }
    return GEOTAB_OK;
}

/* --- second-mesh directories, searched on demand ----------------------- */

/* The point/zone tables' directories are keyed by 2nd mesh code and can be
 * thousands of entries (potazone: 5258 = 63 KB), too big to hold in the
 * module RAM. Search the directory region of the file: 12-byte entries,
 * the same order as lookup.py. */
static int dir2_find(struct geotab *t, int f, unsigned key, unsigned *first,
                     unsigned *count)
{
    const struct geotab_hdr *h = &t->h[f];
    struct dir_ent e;
    unsigned lo = 0, hi = h->ndir;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (rd(t, f, &e, 12, h->diroff + 12ULL * mid) != GEOTAB_OK)
            return GEOTAB_ERR_IO;
        if (e.key < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < h->ndir) {
        if (rd(t, f, &e, 12, h->diroff + 12ULL * lo) != GEOTAB_OK)
            return GEOTAB_ERR_IO;
        if (e.key == key) {
            *first = e.first;
            *count = e.count;
            return GEOTAB_OK;
        }
    }
    return GEOTAB_ERR_TABLE;
}

/* --- distance and bearing (lookup.py distance_bearing) ----------------- */

static void dist_bearing(double lat1, double lon1, double lat2, double lon2,
                         double *d, double *brg)
{
    const double R = 6371000.0;
    double p1 = lat1 * (M_PI / 180.0);
    double p2 = lat2 * (M_PI / 180.0);
    double dl = (lon2 - lon1) * (M_PI / 180.0);
    double s1 = sin((p2 - p1) / 2.0);
    double s2 = sin(dl / 2.0);
    double c1 = cos(p1), c2 = cos(p2);
    double sp1 = sin(p1), sp2 = sin(p2);
    double a = s1 * s1 + c1 * c2 * s2 * s2;
    double sa = sqrt(a);
    double y = sin(dl) * c2;
    double x = c1 * sp2 - sp1 * c2 * cos(dl);
    double deg = atan2(y, x) * (180.0 / M_PI);
    double b = fmod(deg + 360.0, 360.0);
    if (b < 0)
        b += 360.0;
    *d = 2.0 * R * asin(sa > 1.0 ? 1.0 : sa);
    *brg = b;
}

/* Python's round(): half to even (the zone bbox/polygon use int deg*1e6). */
static long long py_round(double x)
{
    long long fl = (long long)floor(x);
    double f = x - (double)fl;
    if (f < 0.5)
        return fl;
    if (f > 0.5)
        return fl + 1;
    return (fl % 2 == 0) ? fl : fl + 1;
}

/* --- zones containing the point (lookup.py ZoneFile.containing) -------- */

/* Even-odd test, the same way lookup.py computes it: integer bbox, then
 * ray intersections as double (xi = x0 + (la-y0)*(x1-x0)/(y1-y0)).
 * Returns 1 inside, 0 outside, or a negative error code. */
static int zone_contains(struct geotab *t, int pf, int zf, unsigned recno,
                         long long lat_e7, long long lon_e7)
{
    const struct geotab_hdr *h = &t->h[pf];
    double lat = (double)lat_e7 / 1e7, lon = (double)lon_e7 / 1e7;
    long long la = py_round(lat * 1e6), lo = py_round(lon * 1e6);
    unsigned char rec[56];
    unsigned zoff, zlen, nr, r, i;
    int inside = 0;

    if (recno >= h->nrec)
        return GEOTAB_ERR_TABLE;
    if (rd(t, pf, rec, 56, h->recoff + 56ULL * recno) != GEOTAB_OK)
        return GEOTAB_ERR_IO;
    zoff = u32(rec + 40);
    zlen = u32(rec + 44);
    if (zlen < 20)
        return GEOTAB_ERR_TABLE;
    {
        unsigned char box[20];
        long long a0, o0, a1, o1;
        if (rd(t, zf, box, 20, zoff) != GEOTAB_OK)
            return GEOTAB_ERR_IO;
        a0 = i32ll(box + 0);
        o0 = i32ll(box + 4);
        a1 = i32ll(box + 8);
        o1 = i32ll(box + 12);
        nr = u32(box + 16);
        if (!(a0 <= la && la <= a1 && o0 <= lo && lo <= o1))
            return 0;
    }
    {
        unsigned pos = 20; /* relative to zoff */
        for (r = 0; r < nr; r++) {
            unsigned char np[4];
            /* the rings stay inside the zone's record (zlen bytes) */
            if (pos > zlen - 4)
                return GEOTAB_ERR_TABLE;
            if (rd(t, zf, np, 4, zoff + pos) != GEOTAB_OK)
                return GEOTAB_ERR_IO;
            pos += 4;
            {
                unsigned npts = u32(np);
                if (npts > (zlen - pos) / 8)
                    return GEOTAB_ERR_TABLE;
                for (i = 0; i + 1 < npts; i++) {
                    unsigned char v[16];
                    long long y0, x0, y1, x1;
                    /* edge i joins point i and i + 1 (8 bytes each) */
                    if (rd(t, zf, v, 16, zoff + pos + 8ULL * i) != GEOTAB_OK)
                        return GEOTAB_ERR_IO;
                    y0 = i32ll(v + 0);
                    x0 = i32ll(v + 4);
                    y1 = i32ll(v + 8);
                    x1 = i32ll(v + 12);
                    if ((y0 <= la) != (y1 <= la)) {
                        double xi = (double)x0 +
                            (double)((la - y0) * (x1 - x0)) / (double)(y1 - y0);
                        if (xi > (double)lo)
                            inside = !inside;
                    }
                }
                pos += 8 * npts;
            }
        }
    }
    return inside;
}

/* List the zone hits of the point (the zone file's aux lists point record
 * numbers, second-mesh directory). */
static int zone_hits(struct geotab *t, int pf, int zf, unsigned mesh,
                    long long lat_e7, long long lon_e7, char *zone_out,
                    int *n_zone, int *n_dropped)
{
    const struct geotab_hdr *h = &t->h[pf];
    unsigned first, count, i;
    unsigned char rec[56];

    *n_zone = 0;
    *n_dropped = 0;
    if (dir2_find(t, zf, mesh, &first, &count) != GEOTAB_OK)
        return GEOTAB_OK; /* no zones in this mesh */
    if (!run_ok(first, count, t->h[zf].naux))
        return GEOTAB_ERR_TABLE;
    for (i = first; i < first + count; ) {
        unsigned take = first + count - i;
        unsigned char nums[256];
        if (take > 64)
            take = 64;
        if (rd(t, zf, nums, 4 * take, t->h[zf].auxoff + 4ULL * i) != GEOTAB_OK)
            return GEOTAB_ERR_IO;
        {
            unsigned j;
            for (j = 0; j < take; j++, i++) {
                int in = zone_contains(t, pf, zf, u32(nums + 4 * j), lat_e7, lon_e7);
                if (in < 0)
                    return in; /* an error is not "inside" */
                if (!in)
                    continue;
                if (rd(t, pf, rec, 56, h->recoff + 56ULL * u32(nums + 4 * j)) != GEOTAB_OK)
                    return GEOTAB_ERR_IO;
                if (*n_zone < GEOTAB_ZONE_MAX)
                    copy_field(zone_out + (size_t)(*n_zone) * 17, 17, rec, 16);
                else
                    (*n_dropped)++;
                (*n_zone)++;
            }
        }
    }
    return GEOTAB_OK;
}

/* --- nearest points (lookup.py PointFile.near, k = GEOTAB_NEAR_MAX) ---- */

/* Candidates come in a fixed order (mesh rows, then records); Python's
 * stable sort equals sorting by (dist, seq), so keep the first k of that
 * total order incrementally. */
struct cand { double dist, brg; unsigned long long seq; unsigned rec; };

static int cand_cmp(const struct cand *a, const struct cand *b)
{
    if (a->dist < b->dist)
        return -1;
    if (a->dist > b->dist)
        return 1;
    return a->seq < b->seq ? -1 : (a->seq > b->seq ? 1 : 0);
}

static void top_insert(struct cand *top, unsigned *n, const struct cand *c)
{
    const unsigned k = GEOTAB_NEAR_MAX;
    unsigned q = 0;
    while (q < *n && cand_cmp(c, &top[q]) >= 0)
        q++;
    if (*n == k) {
        if (q < k) {
            memmove(&top[q + 1], &top[q], (k - 1 - q) * sizeof *c);
            top[q] = *c;
        }
    } else if (q < *n) {
        memmove(&top[q + 1], &top[q], (*n - q) * sizeof *c);
        top[q] = *c;
        (*n)++;
    } else {
        top[(*n)++] = *c;
    }
}

static int near_points(struct geotab *t, int pf, long long a, long long b,
                      double lat, double lon, struct geotab_near *out, int *n_out)
{
    const struct geotab_hdr *h = &t->h[pf];
    struct cand top[GEOTAB_NEAR_MAX];
    unsigned ntop = 0;
    unsigned long long seq = 0;
    unsigned char rec[56];
    int da, db, e;

    for (da = -2; da <= 2; da++) {
        long long ar = a + da;
        long long p = ar / 8, q = ar % 8;
        for (db = -2; db <= 2; db++) {
            long long br = b + db;
            long long u = br / 8, w = br % 8;
            unsigned mesh = (unsigned)((p * 100 + u) * 100 + q * 10 + w);
            unsigned first, count, i;
            if (dir2_find(t, pf, mesh, &first, &count) != GEOTAB_OK)
                continue; /* no points in this mesh */
            if (!run_ok(first, count, h->nrec))
                return GEOTAB_ERR_TABLE;
            for (i = first; i < first + count; ) {
                unsigned take = first + count - i;
                unsigned j;
                if (take > 142) /* 142 x 56 B = 7952 B < scratch */
                    take = 142;
                if (rd(t, pf, t->mem, 56 * take, h->recoff + 56ULL * i) != GEOTAB_OK)
                    return GEOTAB_ERR_IO;
                for (j = 0; j < take; j++, i++) {
                    const unsigned char *r = t->mem + 56ULL * j;
                    struct cand c;
                    dist_bearing(lat, lon, (double)i32ll(r + 20) / 1e6,
                                 (double)i32ll(r + 24) / 1e6, &c.dist, &c.brg);
                    c.seq = seq++;
                    c.rec = i;
                    top_insert(top, &ntop, &c);
                }
            }
        }
    }

    *n_out = (int)ntop;
    for (e = 0; e < (int)ntop; e++) {
        if (rd(t, pf, rec, 56, h->recoff + 56ULL * top[e].rec) != GEOTAB_OK)
            return GEOTAB_ERR_IO;
        copy_field(out[e].ref, sizeof out[e].ref, rec, 16);
        out[e].dist_m = top[e].dist;
        out[e].bearing = top[e].brg;
    }
    return GEOTAB_OK;
}

/* --- open / close / query ---------------------------------------------- */

int geotab_open(struct geotab *t, const char *dir, const struct geotab_file *file,
                void *mem, unsigned mem_size)
{
    int i, e;
    unsigned room;

    memset(t, 0, sizeof *t);
    t->file = file;
    t->mem = mem;
    t->mem_size = mem_size;
    for (i = 0; i < F_N; i++)
        t->f[i] = -1;

    for (i = 0; i < F_N; i++) {
        char path[96];
        if (make_path(path, sizeof path, dir, KNAME[i]) != 0)
            return GEOTAB_ERR_NO_MEM; /* path too long */
        t->f[i] = file->open(path, file->ctx);
        if (t->f[i] < 0)
            return GEOTAB_ERR_IO;
    }
    for (i = 0; i < F_N; i++)
        if ((e = load_hdr(t, i)) != GEOTAB_OK)
            return e;
    /* the two directories must fit behind the scratch area; the counts are
     * compared one by one (12 x a damaged count overflows 32 bits and
     * looked small: the loop below then wrote far past the block) */
    if (mem_size < GEOTAB_SCRATCH)
        return GEOTAB_ERR_NO_MEM;
    room = (mem_size - GEOTAB_SCRATCH) / 12;
    if (t->h[F_MUNIQT].ndir > room || t->h[F_TOWNQT].ndir > room - t->h[F_MUNIQT].ndir)
        return GEOTAB_ERR_NO_MEM;
    {
        int f[2] = { F_MUNIQT, F_TOWNQT };
        for (i = 0; i < 2; i++) {
            struct dir_ent *d = dir_at(t, f[i]);
            for (e = 0; e < (int)t->h[f[i]].ndir; e++)
                if (rd(t, f[i], &d[e], 12, t->h[f[i]].diroff + 12ULL * e) != GEOTAB_OK)
                    return GEOTAB_ERR_IO;
        }
    }
    return GEOTAB_OK;
}

void geotab_close(struct geotab *t)
{
    int i;
    for (i = 0; i < F_N; i++)
        if (t->f[i] >= 0)
            t->file->close(t->f[i], t->file->ctx);
    for (i = 0; i < F_N; i++)
        t->f[i] = -1;
}

int geotab_query(struct geotab *t, long long lat_e7, long long lon_e7,
                 struct geotab_result *r)
{
    double lat = (double)lat_e7 / 1e7, lon = (double)lon_e7 / 1e7;
    /* 3rd mesh (meshcode.mesh3_code via QuadTreeFile.lookup):
     *   A = floor(lat*120), B = floor((lon-100)*80)
     *   p,ra = divmod(A,80)  q,r = divmod(ra,10)
     *   u,rb = divmod(B,80)  v,w = divmod(rb,10)
     *   m1 = p*100+u, code3 = m1*10000 + (q*10+v)*100 + r*10 + w */
    long long A = lat_e7 * 120LL / 10000000LL;
    long long B = (lon_e7 - 100LL * 10000000LL) * 80LL / 10000000LL;
    long long p1 = A / 80, ra = A % 80, q1 = ra / 10, r1 = ra % 10;
    long long u1 = B / 80, rb = B % 80, v1 = rb / 10, w1 = rb % 10;
    long long m1 = p1 * 100 + u1;
    unsigned code3 = (unsigned)(m1 * 10000 + (q1 * 10 + v1) * 100 + r1 * 10 + w1);
    /* 2nd mesh (meshcode.mesh2_code): a2 = floor(lat*12), b2 =
     * floor((lon-100)*8); (p*100+u)*100 + q*10 + v, p,q = divmod(a2,8),
     * u,v = divmod(b2,8) */
    long long a2 = lat_e7 * 12LL / 10000000LL;
    long long b2 = (lon_e7 - 100LL * 10000000LL) * 8LL / 10000000LL;
    unsigned mesh2 = (unsigned)((a2 / 8) * 100 + (b2 / 8)) * 100 +
                     (a2 % 8) * 10 + (b2 % 8);
    /* quadtree cells (meshcode.cell): Y = floor(lat*120*2^D),
     * X = floor((lon-100)*80*2^D); sy/sx are the D low bits */
    long long sy5 = (lat_e7 * 120LL * 32 / 10000000LL) & 31;
    long long sx5 = ((lon_e7 - 100LL * 10000000LL) * 80LL * 32 / 10000000LL) & 31;
    long long sy3 = (lat_e7 * 120LL * 8 / 10000000LL) & 7;
    long long sx3 = ((lon_e7 - 100LL * 10000000LL) * 80LL * 8 / 10000000LL) & 7;
    unsigned long val;
    int level, e;

    memset(r, 0, sizeof *r);

    /* Outside the area of the mesh codes (two digits each for latitude x
     * 1.5 and longitude - 100: latitude 0 to under 66 2/3, longitude 100
     * to under 200) no table has an answer. Without this the codes of such
     * a point wrap into Japan's (the divisions above round toward zero and
     * a negative part borrows from the digits before it): 36N 40E answered
     * with a municipality of the Kanto plain. lookup.py: in_mesh_area. */
    if (lat_e7 < 0 || lat_e7 > 666666666LL ||
        lon_e7 < 1000000000LL || lon_e7 >= 2000000000LL)
        return GEOTAB_OK;

    /* muni: the quadtree value IS the muni code; muni.bin is searched by
     * code (lookup.py MuniFile.get), not indexed by it */
    if ((e = qt_lookup(t, F_MUNIQT, "muniqt", (unsigned)m1, code3, sy5, sx5, &val,
                      &level)) != GEOTAB_OK)
        return e;
    r->muni_code = (unsigned)val;
    r->near_boundary = (level == (int)t->h[F_MUNIQT].depth);
    if (val != 0) {
        unsigned char rec[264];
        long long mi;
        if ((mi = muni_bsearch(t, (unsigned)val)) < 0)
            return GEOTAB_ERR_TABLE;
        if (rd(t, F_MUNI, rec, 264, t->h[F_MUNI].recoff + 264ULL * (unsigned)mi) != GEOTAB_OK)
            return GEOTAB_ERR_IO;
        r->has_muni = 1;
        copy_field(r->jcc, sizeof r->jcc, rec + 4, 8);
        copy_field(r->jcc_ward, sizeof r->jcc_ward, rec + 12, 8);
        copy_field(r->jcg, sizeof r->jcg, rec + 20, 8);
        copy_field(r->hamlog, sizeof r->hamlog, rec + 28, 4);
        copy_field(r->pref, sizeof r->pref, rec + 32, 12);
        copy_field(r->gun, sizeof r->gun, rec + 44, 24);
        copy_field(r->city, sizeof r->city, rec + 68, 36);
        copy_field(r->wardname, sizeof r->wardname, rec + 104, 24);
        copy_field(r->pref_en, sizeof r->pref_en, rec + 192, 12);
        copy_field(r->city_en, sizeof r->city_en, rec + 204, 20);
        copy_field(r->ward_en, sizeof r->ward_en, rec + 224, 20);
        copy_field(r->jcg_en, sizeof r->jcg_en, rec + 244, 20);
    }

    /* town */
    if ((e = qt_lookup(t, F_TOWNQT, "townqt", (unsigned)m1, code3, sy3, sx3, &val,
                      &level)) != GEOTAB_OK)
        return e;
    if (val != 0) {
        unsigned recno = (unsigned)val - 1;
        unsigned char rec[40];
        if (recno >= t->h[F_TOWN].nrec)
            return GEOTAB_ERR_TABLE;
        if (rd(t, F_TOWN, rec, 40, t->h[F_TOWN].recoff + 40ULL * recno) != GEOTAB_OK)
            return GEOTAB_ERR_IO;
        r->has_town = 1;
        r->town_key = u64(rec);
        /* both names lie inside the string pool (naux bytes) */
        if ((unsigned long long)u32(rec + 24) + u16(rec + 28) > t->h[F_TOWN].naux ||
            (unsigned long long)u32(rec + 32) + u16(rec + 36) > t->h[F_TOWN].naux)
            return GEOTAB_ERR_TABLE;
        if (rd_pool(t, F_TOWN, r->town_name, sizeof r->town_name,
                    t->h[F_TOWN].auxoff + u32(rec + 24), u16(rec + 28)) != GEOTAB_OK)
            return GEOTAB_ERR_IO;
        if (rd_pool(t, F_TOWN, r->town_en, sizeof r->town_en,
                    t->h[F_TOWN].auxoff + u32(rec + 32), u16(rec + 36)) != GEOTAB_OK)
            return GEOTAB_ERR_IO;
        r->town_en_approx = u16(rec + 30) & 1;
        r->town_other_muni = (r->muni_code != 0 && u32(rec + 8) != r->muni_code);
    }

    /* SOTA / POTA */
    if ((e = near_points(t, F_SOTA, a2, b2, lat, lon, r->sota_near,
                        &r->n_sota_near)) != GEOTAB_OK)
        return e;
    if ((e = zone_hits(t, F_SOTA, F_SOTAZONE, mesh2, lat_e7, lon_e7,
                      (char *)r->sota_zone, &r->n_sota_zone,
                      &r->sota_zone_dropped)) != GEOTAB_OK)
        return e;
    if ((e = near_points(t, F_POTA, a2, b2, lat, lon, r->pota_near,
                        &r->n_pota_near)) != GEOTAB_OK)
        return e;
    return zone_hits(t, F_POTA, F_POTAZONE, mesh2, lat_e7, lon_e7,
                    (char *)r->pota_zone, &r->n_pota_zone,
                    &r->pota_zone_dropped);
}
