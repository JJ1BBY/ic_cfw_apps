/* geotab.h — Japan municipality / town / SOTA-POTA zone table reference.
 *
 * Shared by the geoloc radio module (D-2 onward) and the PC test
 * (tests/host/test_pc.c, driven by tests/test_geo.py). No SDK, no stdio:
 * all file access goes through the caller's callbacks (geotab_file) and all
 * working memory is the mem block passed to geotab_open, so the same object
 * file runs on the PC (fopen/fseek/fread) and on the radio (ic_file_*).
 *
 * Table format: tools/geodata/README.md. The reference implementation this
 * must match is tools/geodata/lookup.py; the expected values are
 * D:\src\ic705-geodata\tests\testpairs.csv (87 lines) and
 * tools/geodata/testpoints.csv (43 lines).
 *
 * (MIT, ours)
 */
#ifndef GEOTAB_H
#define GEOTAB_H

/* File callbacks, shaped like ic_file_* (design: agents/QUESTIONS.md,
 * answer to D-0). Paths are relative to the tables directory and opened
 * read-only. Return 0 on success, a negative error code on failure. */
struct geotab_file {
    int  (*open)(const char *path, void *ctx);   /* handle >= 0, < 0 error */
    int  (*read)(int h, void *buf, unsigned len, void *ctx); /* bytes read, < 0 error */
    int  (*seek)(int h, unsigned long off, void *ctx);       /* 0 ok */
    void (*close)(int h, void *ctx);
    void *ctx;
};

#define GEOTAB_NEAR_MAX 5   /* matches lookup.py query(): nearest k=5 */
struct geotab_near {
    char   ref[17];   /* 16-byte table field + NUL; e.g. "JP-2038" (ASCII) */
    double dist_m;    /* great-circle distance, meters (R = 6371 km) */
    double bearing;   /* degrees, [0, 360) */
};

#define GEOTAB_ZONE_MAX 16  /* extra hits beyond this are dropped (counted) */

/* One query's answer. Strings are NUL-terminated; Japanese is UTF-8,
 * romaji/refs are ASCII. */
struct geotab_result {
    /* municipality: muniqt.bin leaf -> muni.bin record */
    int  has_muni;
    unsigned muni_code;   /* 5-digit code, 0 = no municipality */
    int  near_boundary;   /* muniqt leaf at the finest cell (within one cell
                             of a boundary, lookup.py muni_edge) */
    /* one byte more than the record fields: a field may be filled to the
     * brim (no NUL in the table), and the copy must leave room for one */
    char jcc[9], jcc_ward[9], jcg[9], hamlog[5];
    char pref[13], gun[25], city[37], wardname[25];
    char pref_en[13], city_en[21], ward_en[21], jcg_en[21];
    /* town: townqt.bin leaf value (record number + 1) -> town.bin record */
    int  has_town;
    unsigned long long town_key;   /* 11-digit key, e.g. 13100100001 */
    char town_name[64];            /* UTF-8 (observed max 18 bytes) */
    char town_en[64];              /* ASCII romaji (observed max 23 bytes) */
    int  town_en_approx;           /* en_flags & 1 */
    int  town_other_muni;          /* town's muni != the looked-up code */
    /* nearest points in a 5x5 second-mesh window, stable-sorted by distance */
    int  n_sota_near, n_pota_near;  /* <= GEOTAB_NEAR_MAX */
    struct geotab_near sota_near[GEOTAB_NEAR_MAX], pota_near[GEOTAB_NEAR_MAX];
    /* zones containing the point (bbox filter + even-odd polygon test) */
    int  n_sota_zone, n_pota_zone;  /* <= GEOTAB_ZONE_MAX */
    int  sota_zone_dropped, pota_zone_dropped; /* hits beyond GEOTAB_ZONE_MAX */
    char sota_zone[GEOTAB_ZONE_MAX][17], pota_zone[GEOTAB_ZONE_MAX][17];
};

/* Error codes (geotab_open / geotab_query return). */
#define GEOTAB_OK 0
#define GEOTAB_ERR_IO (-1)
#define GEOTAB_ERR_BAD_HEADER (-2)
#define GEOTAB_ERR_NO_MEM (-3)
#define GEOTAB_ERR_TABLE (-4)

/* The 64-byte table header (tools/geodata/geofile.py). */
struct geotab_hdr {
    unsigned char magic[8];
    unsigned short ver;   /* 2 bytes; keeps the struct 64 B, no padding */
    unsigned char kind, depth;
    unsigned nrec, recsize, recoff, naux, auxoff, ndir, diroff;
    unsigned char date[8], tag[16];
};

/* Eight tables: muniqt, muni, townqt, town, sota, pota, sotazone, potazone.
 * The first-mesh directories (muniqt, townqt) are held in RAM; the
 * second-mesh directories (the rest) are searched on demand, because
 * potazone alone has 5258 entries (63 KB) — too much for the module RAM. */
struct geotab {
    const struct geotab_file *file;
    int   f[8];              /* open handles, < 0 until open() */
    struct geotab_hdr h[8];  /* headers */
    /* the mem block, laid out by geotab_open: scratch, then the two
     * first-mesh directory entries (12 bytes each). */
    unsigned char *mem;
    unsigned mem_size;
};

/* Scratch area: point-record batches (142 x 56 B max), string reads,
 * zone point-number batches. 8 KiB covers the current tables with room. */
#define GEOTAB_SCRATCH 8192u
/* GEOTAB_SCRATCH plus the muniqt/townqt directories of the current tables
 * (12 B x 176 / 167 entries). geotab_open requires the full size for
 * whatever tables are actually opened. */
#define GEOTAB_MIN_MEM 12308u

/* Opens the eight tables in dir, verifies the headers, and fills the two
 * small directories. Returns GEOTAB_OK or a negative error code. */
int geotab_open(struct geotab *t, const char *dir, const struct geotab_file *file,
                void *mem, unsigned mem_size);
void geotab_close(struct geotab *t);

/* Look up lat_e7/lon_e7 (degrees * 10^7, e.g. 356812360 / 138358800).
 * The integer values drive the quadtree and polygon tests exactly as
 * lookup.py's Fraction(str) arithmetic; distances use lat_e7/1e7 as a
 * double, which equals float("35.681236"). Returns GEOTAB_OK or a
 * negative error code; a miss leaves the relevant has_ flag 0. A point
 * outside the mesh codes' area (latitude 0 to under 66 2/3, longitude 100
 * to under 200) is a miss of everything. A damaged table (an offset or a
 * count that points outside its file) is GEOTAB_ERR_TABLE or
 * GEOTAB_ERR_IO, never a read or write outside the caller's memory. */
int geotab_query(struct geotab *t, long long lat_e7, long long lon_e7,
                 struct geotab_result *r);

#endif
