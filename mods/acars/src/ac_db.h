/* SPDX-License-Identifier: MIT */
/* The aircraft data on the card, C:\IC-705\ACARS\ACDB.BIN (tools/acars/acdb.py makes it from
 * the OpenSky Network's aircraft database, which each person downloads).
 *
 * ACDB.BIN, "ACD2" (little-endian; about 19 MB for 582,000 aircraft):
 *   header 32 bytes: "ACD2", u32 records, u32 types, u32 at: records, types, small pool, big pool, 0
 *   records, sorted by key, AC_DB_FREC bytes: key[8], type u24, serial u24 (big pool),
 *       line, built, first flight, country, operator's callsign: u16 each (small pool)
 *   types (what aircraft of one type share), AC_DB_FTYPE bytes: typecode u16 (small),
 *       model u24, maker u24 (big), maker's ICAO name u16, class u16, engines u16 (small)
 *   small pool: 0-ended strings, each at an even offset; a u16 is the offset / 2 (0 = empty)
 *   big pool: 0-ended strings; a u24 is the offset (0 = empty)
 * A record of the module (one a slot) holds the strings: AC_DB_REC bytes, the key, then the
 * fields of AC_DB_FIELDS at their widths (what DETAIL can show of each). Pure C: no SDK, no C library. */
#ifndef ACARS_AC_DB_H
#define ACARS_AC_DB_H
#include <stdint.h>

#define AC_DB_HEAD 32u
#define AC_DB_KEY 8u
#define AC_DB_FREC 24u                      /* a record in the file */
#define AC_DB_FTYPE 14u                     /* a type in the file */
#define AC_DB_REC 204u                      /* a record in the module, the strings */
#define AC_DB_LONGEST 26u                   /* the widest field */
enum { AC_DB_TYPE, AC_DB_MODEL, AC_DB_MAKER, AC_DB_MAKER_ICAO, AC_DB_CLASS, AC_DB_ENGINES, AC_DB_SERIAL,
       AC_DB_LINE, AC_DB_BUILT, AC_DB_FIRST_FLIGHT, AC_DB_COUNTRY, AC_DB_CALLSIGN, AC_DB_FIELDS };
enum { AC_DB_UNKNOWN, AC_DB_FOUND, AC_DB_NOT_FOUND };

struct ac_db_file {
    uint32_t records, types, at_records, at_types, at_small, at_big;
};

/* the header: 1 when it is an ACD2 file */
int ac_db_head(const uint8_t *head, struct ac_db_file *f);
/* the key of an address field (".JA801A" -> "JA801A", "..B-KKO" -> "BKKO"): AC_DB_KEY bytes,
 * 0-filled; 0 when nothing is left */
int ac_db_key(const char *addr, uint8_t *key);
/* -1, 0, 1: key a before, the same as, after key b */
int ac_db_cmp(const uint8_t *a, const uint8_t *b);
/* where field f's string is in the file, from a file record and its type (0 = empty);
 * the type's index of a file record */
uint32_t ac_db_where(const struct ac_db_file *f, const uint8_t *frec, const uint8_t *ftype, uint32_t field);
uint32_t ac_db_type_of(const uint8_t *frec);
/* field f's width in the module's record; put a string there (cut, 0-filled) */
uint32_t ac_db_width(uint32_t field);
void ac_db_put(uint8_t *rec, uint32_t field, const char *s, uint32_t n);
/* field f of a module record, 0-ended in out (AC_DB_LONGEST + 1 bytes); its length */
uint32_t ac_db_field(const uint8_t *rec, uint32_t f, char *out);

#endif
