/* FT8 module: the countries of a slot's CQ lines (MIT). The table is
 * C:\IC-705\FT8\CTY.BIN on the card (tools/ft8cty/make.py makes it from
 * cty.dat); without it no country is shown. Worker thread only (file calls).
 * The file is opened once per slot that has a CQ not seen before, and
 * closed again; the last SEEN callsigns are remembered (a CQ comes again
 * every 30 s), so most slots read nothing. A slot is filled in two steps
 * (ft8.c): first from what is remembered, without any file call, and the
 * list is shown; then the rest from the card.
 * No file, a file that is not a table, or a read that fails (the card taken
 * out): no country for the callsigns not remembered, nothing is remembered
 * from the failed read, and the file is tried again RETRY slots later (a card
 * put back, or one with the table, is found without starting FT8 again).
 * Flags: a CTY.BIN with the flags block gives each
 * country's flag; it is read with the name and kept by its number in a cache
 * of FLAGS pictures, which the band and the panel draw (ft8_flag_pixels).
 * The tables are taken from the heap (the module's area in the SD builds is
 * full); without the memory no country is looked up. */
#include <string.h>
#include "ic705.h"
#include "ft8_shared.h"
#include "cty.h"

#define SEEN 32                                 /* 12 before: a busy band has more stations calling CQ in turn */
static int handle = -1;
static uint32_t stamp, missing;                 /* missing: slots until the file is tried again, 0 = it may be used */
static struct seen { char call[12]; char name[sizeof ((struct ft8_decode *)0)->country]; uint8_t flag; uint32_t used; } *seen;
static struct cty *table;
#define FLAGS 32                                /* flag pictures kept: as many as callsigns remembered */
static struct flag { uint32_t n, used; uint8_t px[CTY_FLAG_BYTES]; } *flags;   /* n: the flag's number + 1, 0 = free */

static int memory(void)
{
    if (!seen)
        seen = ic_alloc(SEEN * sizeof *seen);
    if (!table)
        table = ic_alloc(sizeof *table);
    if (!flags)
        flags = ic_alloc(FLAGS * sizeof *flags);
    return seen && table && flags;
}

/* the pixels of flag n (cty_flag's number), or 0 when it is not kept */
const uint8_t *ft8_flag_pixels(uint32_t n)
{
    for (int j = 0; n && flags && j < FLAGS; j++)
        if (flags[j].n == n) {
            flags[j].used = ++stamp;
            return flags[j].px;
        }
    return 0;
}

const uint32_t *ft8_flag_palette(void)
{
    return table ? table->pal : 0;
}

#define RETRY 8u                                /* 2 minutes of FT8 slots */

static int rd(void *ctx, uint32_t offset, void *buf, uint32_t len)
{
    (void)ctx;
    return ic_file_seek(handle, offset) < 0 || ic_file_read(handle, buf, len) != (int)len;
}

uint32_t ft8_cty_fill(struct ft8_slot *s, int card)
{
    static const char path[] = "C:\\IC-705\\FT8\\CTY.BIN";
    int tried = 0, looked = 0;
    uint32_t result = 0;
    if (!memory())
        return 0;
    if (missing && !card)
        missing--;                                     /* once a slot */
    for (uint32_t i = 0; i < s->n; i++) {
        struct ft8_decode *d = &s->d[i];
        char call[12];
        if (!card) {
            d->country[0] = 0;
            d->flag = 0;
        }
        if (d->country[0] || !cty_cq_call(d->text, call))
            continue;
        int k = -1, old = 0;
        for (int j = 0; j < SEEN; j++) {
            if (seen[j].used && !strcmp(seen[j].call, call))
                k = j;
            if (seen[j].used < seen[old].used)
                old = j;
        }
        if (k < 0 && !card) {
            if (!missing)
                result++;                              /* for the second step */
            continue;
        }
        if (k < 0) {
            if (missing)
                continue;                              /* no table on this card: asked again later */
            if (looked) {
                result |= 2u;                          /* one callsign a call: the next one */
                continue;
            }
            looked = 1;
            if (handle < 0 && !tried) {
                tried = 1;
                handle = ic_file_open(path, 0);
                if (handle < 0 || !cty_open(table, rd, 0)) {
                    ic_log(handle < 0 ? "ft8.cty_no_file" : "ft8.cty_bad_file");
                    missing = RETRY;
                    continue;                          /* the callsigns remembered are still shown */
                }
            }
            if (handle < 0)
                continue;
            char name[CTY_NAME];
            uint32_t ent = cty_lookup(table, call), f = 0;
            name[0] = 0;
            int old_f = 0;
            for (int j = 0; j < FLAGS; j++)
                if (flags[j].used < flags[old_f].used)
                    old_f = j;
            if (ent != CTY_NONE && cty_name(table, ent, name)) {
                uint8_t px[CTY_FLAG_BYTES];
                f = (uint32_t)cty_flag(table, ent, px);
                if (f && !ft8_flag_pixels(f)) {        /* not kept yet: in place of the one least used */
                    flags[old_f].n = f;
                    flags[old_f].used = ++stamp;
                    memcpy(flags[old_f].px, px, sizeof px);
                }
            }
            if (table->err) {                           /* the card went away, or the file is damaged */
                ic_log("ft8.cty_read_failed");
                missing = RETRY;
                continue;
            }
            k = old;
            strcpy(seen[k].call, call);
            strncpy(seen[k].name, name, sizeof seen[k].name - 1);
            seen[k].name[sizeof seen[k].name - 1] = 0;
            seen[k].flag = (uint8_t)f;
        }
        seen[k].used = ++stamp;
        strcpy(d->country, seen[k].name);
        d->flag = seen[k].flag;
        if (card && d->country[0])
            result |= 1u;
    }
    if (handle >= 0) {
        ic_log_u32("ft8.cty_reads", table->reads);
        ic_file_close(handle);
        handle = -1;
    }
    return result;
}
