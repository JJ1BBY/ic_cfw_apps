/* Core: the radio's own update leaves this project's loader alone (MIT, see core/LICENSE).
 *
 * The stock update writes the whole DAT: first the loaders' 64 KB, if the flash has anything else there, then
 * the side that is not running. A stock DAT would so take core/src/side_loader.c out again, with an erase of
 * the one block that has no spare copy. In a mod built with --keep-loader the harness sends the update's
 * compare of a 64 KB block through here (profile [loader_keep]): when the flash has exactly the DAT's loaders
 * plus side_loader.c, it is told "the same", and does not write that block. Everything else of the update is
 * as it is: the DAT is not changed, and all its checks (the sums, the versions) see the file as it came. Any
 * other difference (another loader version) is answered truthfully. The same for a loader into which
 * loader_write.c has put only some of the code yet (the stock jump, bytes between the stages). */
#include <stdint.h>

#define FLASH    0x18000000u
#define BLOCK    0x10000u
#define PAYLOAD  0x1000u                    /* tools/ic705mod/sideloader.py PAYLOAD_AT, up to the second stage */
#define STAGE2   0x4000u

volatile uint32_t ic__lk_kept;              /* how often the loaders' block was left alone */

int ic__lk_compare(const uint32_t *dat, const uint32_t *flash, uint32_t n)
{
    if ((uint32_t)flash == FLASH && n == BLOCK) {
        uint32_t i, ours = 0, in = flash[IC_LK_JUMP / 4u] == 0xE51FF000u;
        for (i = 0; i < BLOCK / 4u; i++) {
            if (dat[i] == flash[i])
                continue;
            ours = 1;
            if (i == IC_LK_JUMP / 4u ? !in || dat[i] != 0xE51FF004u
                : i == IC_LK_JUMP / 4u + 2u ? dat[i] != 0xFFFFFFFFu || (in ? flash[i] != FLASH + PAYLOAD : ~flash[i] & (FLASH + PAYLOAD))
                : i < PAYLOAD / 4u || i >= STAGE2 / 4u || dat[i] != 0xFFFFFFFFu)
                break;
        }
        if (i == BLOCK / 4u && ours) {
            ic__lk_kept++;
            return 0;
        }
    }
    return ((int (*)(const void *, const void *, uint32_t))IC_LK_ORIGINAL)(dat, flash, n);
}
