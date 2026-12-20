/* FT8 module: the callsign hash table (hash.c), MIT */
#ifndef FT8_HASH_H
#define FT8_HASH_H
#include <stdint.h>

#define FT8_NHASH 64
uint32_t ft8_hash_bytes(void);                  /* the table's memory */
void ft8_hash_init(void *zeroed);               /* ft8_hash_bytes() bytes of zeros */
void ft8_hash_keep(const char *call);           /* this callsign (the string is read at every save) is never replaced */
void ft8_hash_save(const char *callsign, uint32_t hash22);
/* the callsign whose 22-bit hash, shifted right by `shift` (12: a 10-bit hash, 10: 12 bits, 0), is `hash`; 1 = found */
int ft8_hash_find(uint32_t hash, int shift, char callsign[12]);
#endif
