/* FT8 SNR estimate (snr.c), MIT */
#include "ft8/decode.h"

#ifndef SNR_OFFSET
#define SNR_OFFSET (-25.0f)               /* fitted on the PC: tests/test_ft8_snr.py */
#endif
#ifndef SNR_OFFSET_FT4
#define SNR_OFFSET_FT4 (-20.5f)           /* fitted on the PC: tests/test_ft8_snr.py */
#endif

float ft8_noise_power(const ftx_waterfall_t *wf);
/* the histogram from the heap (worker start); 0 = no memory */
int ft8_snr_init(void);
int ft8_snr(const ftx_waterfall_t *wf, const ftx_candidate_t *c, const uint8_t *tones, float noise);
