/* FT8 module: the country of a callsign (MIT). The table is CTY.BIN, made on
 * the PC from cty.dat (tools/ft8cty/make.py, where the layout is written). */
#ifndef FT8_CTY_H
#define FT8_CTY_H
#include <stdint.h>

#define CTY_NONE 0xFFFFu
#define CTY_NAME 24
#define CTY_FLAG_W 16
#define CTY_FLAG_H 11
#define CTY_FLAG_BYTES (CTY_FLAG_W * CTY_FLAG_H / 2)

/* read `len` bytes at `offset` of the table; 0 = ok */
typedef int (*cty_read_t)(void *ctx, uint32_t offset, void *buf, uint32_t len);

struct cty {
    cty_read_t read;
    void *ctx;
    uint32_t ok, n_ent, n_rec, e_off, r_off, i_off;
    uint32_t blk_at;                      /* the record block in blk (first record number), ~0 none */
    uint8_t blk[512];
    uint32_t reads;                       /* block reads so far (for the tests and the log) */
    uint32_t err;                         /* a read failed, or a number of the table is out of range (damaged file) */
    uint32_t f_off, f_n;                  /* the flags block (0: none) and its number of flags */
    uint32_t pal[16];                     /* the flags' colours */
};

/* 1 = a table is there. A file that is cut short or whose header does not fit together is no table. */
int cty_open(struct cty *c, cty_read_t read, void *ctx);
/* entity number, or CTY_NONE (also when the file cannot be read or is damaged: c->err is then set) */
uint32_t cty_lookup(struct cty *c, const char *call);
int cty_name(struct cty *c, uint32_t ent, char out[CTY_NAME]);
/* the entity's flag (tools/ft8cty/flags.py): its number + 1, and its pixels in out; 0 = none */
int cty_flag(struct cty *c, uint32_t ent, uint8_t out[CTY_FLAG_BYTES]);
/* the callsign of a CQ message ("CQ K1ABC FN42", "CQ DX K1ABC FN42", "CQ POTA K1ABC") into out[12]; 0 if none */
int cty_cq_call(const char *text, char out[12]);
#endif
