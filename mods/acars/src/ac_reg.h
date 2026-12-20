/* SPDX-License-Identifier: MIT */
/* From an aircraft's registration to its country's flag, with the table of
 * nationality marks the PC makes (tools/acars/regbin.py; on the card:
 * C:\IC-705\ACARS\REG.BIN). Pure C. The file, little-endian:
 *   "ARG1", u16 entries, u16 flags, 16 * u32 palette (0xAARRGGBB)
 *   entries * 8 bytes: mark[5] (A-Z 0-9, no hyphen, 0-padded), digits,
 *       flag (0xFF = none), 0
 *   flags * 88 bytes: 16 x 11 pixels, two a byte, the left one in the low
 *       four bits, rows from the top (as FT8's flags)
 * An entry fits a registration that starts with its mark; with digits not 0,
 * only when exactly that many characters follow and all are digits (B and
 * five digits: Taiwan). The first entry that fits is taken: the PC puts
 * longer marks and marks with digits first. */
#ifndef ACARS_AC_REG_H
#define ACARS_AC_REG_H
#include <stdint.h>

#define AC_REG_HEAD 72u
#define AC_REG_ENTRY 8u
#define AC_FLAG_W 16u
#define AC_FLAG_H 11u
#define AC_FLAG_BYTES 88u

/* 1 = a file of this kind (the first AC_REG_HEAD bytes); *entries, *flags from it */
int ac_reg_head(const uint8_t *head, uint32_t *entries, uint32_t *flags);
/* the address field (7 characters; leading dots and hyphens are skipped)
 * against the entries: the flag's number, or -1 */
int ac_reg_flag(const uint8_t *entries, uint32_t n, const char *addr);

#endif
