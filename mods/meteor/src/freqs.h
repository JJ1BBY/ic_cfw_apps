/* METEOR: the lines of the frequency list (MIT). Pure C, tested on the PC
 * (tests/test_meteor_freq.py).
 * C:\IC-705\METEOR\FREQS.TXT, one entry a line:
 *     name,dial MHz,mode,TONE|WIDE,tone Hz,threshold dB
 * ("#" starts a note). The dial frequency may be any the 32-bit Hz count
 * holds (up to METEOR_MHZ_MAX MHz: the 1200 MHz band too); whether the radio
 * receives there is the radio's own answer when the entry is chosen. */
#ifndef METEOR_FREQS_H
#define METEOR_FREQS_H

#include <stdint.h>

#define METEOR_MHZ_MAX 4293u                /* 4293.999999 MHz is the most a uint32_t of Hz holds whole */

struct meteor_freq { char name[14]; uint32_t dial_hz; uint8_t mode, kind, thr; uint16_t tone; };

/* "53.754" (MHz, up to 6 decimals; more are dropped) -> Hz; 0 = not a frequency */
uint32_t meteor_parse_mhz(const char *s);
/* one line (to its end or the string's): 1 = an entry in *f */
int meteor_freq_line(const char *s, struct meteor_freq *f);

#endif
