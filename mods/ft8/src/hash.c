/* FT8 module: the callsigns behind the hashes of messages ("<...>"), MIT.
 * Plain C on purpose: the PC test builds it too (tests/test_ft8_hash.py).
 * ft8_lib hands every callsign it decodes to the table; a message that names
 * a station by its hash (10, 12 or 22 bits) is completed from it.
 * FT8_NHASH entries. When all are in use, the new callsign takes the place of
 * the one used longest ago (saved again or found by a lookup: each use gets
 * the next number of a counter). Before, a full table took nothing more: on
 * a busy band it was full after a few minutes, and every station heard later
 * stayed "<...>". The user's own callsign (ft8_hash_keep) is never replaced. */
#include <string.h>
#include "ft8_hash.h"

struct entry { char call[12]; uint32_t hash, used; };   /* used: 0 = free */
static struct entry *tab;
static uint32_t count;
static const char *keep;

uint32_t ft8_hash_bytes(void) { return FT8_NHASH * sizeof(struct entry); }

void ft8_hash_init(void *zeroed) { tab = zeroed; }

void ft8_hash_keep(const char *call) { keep = call; }

static uint32_t next(void)
{
    if (++count == 0) {                          /* after 2^32 uses: all as old as each other */
        for (int i = 0; i < FT8_NHASH; i++)
            if (tab[i].used)
                tab[i].used = 1;
        count = 2;
    }
    return count;
}

void ft8_hash_save(const char *callsign, uint32_t hash)
{
    int at = -1, old = -1;
    if (!tab || !callsign[0])
        return;
    for (int i = 0; i < FT8_NHASH && at < 0; i++)
        if (tab[i].used && tab[i].hash == hash)
            at = i;                              /* known: the callsign again, used now */
    for (int i = 0; i < FT8_NHASH && at < 0; i++)
        if (!tab[i].used)
            at = i;
    if (at < 0) {
        for (int i = 0; i < FT8_NHASH; i++) {
            if (keep && keep[0] && !strcmp(tab[i].call, keep))
                continue;
            if (old < 0 || tab[i].used < tab[old].used)
                old = i;
        }
        at = old;
    }
    if (at < 0)
        return;
    strncpy(tab[at].call, callsign, sizeof tab[at].call - 1);
    tab[at].call[sizeof tab[at].call - 1] = 0;
    tab[at].hash = hash;
    tab[at].used = next();
}

int ft8_hash_find(uint32_t hash, int shift, char callsign[12])
{
    callsign[0] = 0;
    if (!tab)
        return 0;
    for (int i = 0; i < FT8_NHASH; i++)
        if (tab[i].used && ((tab[i].hash & 0x3FFFFFu) >> shift) == hash) {
            strcpy(callsign, tab[i].call);
            tab[i].used = next();
            return 1;
        }
    return 0;
}
