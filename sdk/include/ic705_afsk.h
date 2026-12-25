/* SPDX-License-Identifier: MIT */
/* The common AFSK part (1200 bit/s Bell 202, AX.25 UI frames), a library on the SD card
 * (libs/afsk, AFSK.ICL). A module that uses it asks for it in its
 * module.toml:  [depends] libraries = ["afsk"]  and holds the permissions below. The loader reads
 * the library into heap_a before the module; it costs the module area nothing. */
#ifndef IC705_AFSK_H
#define IC705_AFSK_H
#include <stdint.h>

#define IC_AFSK_FRAME_MAX 330         /* received frame bytes (addresses .. information), no FCS */
#define IC_AFSK_TX_MAX 256            /* a frame to send without FCS (a 200-character line and its addresses fit) */

/* ---- receiving (permission "afsk") ---- */
/* worker thread: on = 1 starts feeding the receive audio to the demodulator (16 KB and its state
 * from ic_alloc, the first time); 0 stops it. 1 = done, 0 = no memory */
int ic_afsk_listen(int on);
/* worker thread, every 20 ms or so: demodulate the audio that came; > 0: the length of a frame whose
 * FCS was right (FCS removed), copied to frame (at most max bytes); 0: none yet. A frame equal to
 * the one just before is dropped (a digipeater's copy). */
int ic_afsk_recv(uint8_t *frame, uint32_t max);
/* 1 while a packet seems to be on the channel (flags heard, until 0.3 s after the last); anywhere */
int ic_afsk_busy(void);

/* ---- sending (permission "tx"), through the radio's own voice TX (this project's rules for transmitting) ---- */
/* worker thread: voice memory T<channel+1> becomes `seconds` (1..10) of silence; the user's
 * recording there is copied aside first (C:\IC-705\AFSKT<n>.BAK, marker .INF) and put back by
 * ic_afsk_restore (also at the next prepare, after a power cut). 1 = ready */
int ic_afsk_prepare(uint32_t channel, uint32_t seconds);
/* worker thread: the user's recording back into the voice memory prepared */
void ic_afsk_restore(void);
struct ic_afsk_send {
    uint32_t channel;                 /* the voice memory prepared (0..7) */
    const uint8_t *frame[2];          /* one or two frames, sent back to back */
    uint32_t n[2];                    /* their lengths (n[1] = 0: one frame) */
    uint32_t pre_ms;                  /* flags before the first frame (TXDELAY), 0 = 300 */
    uint32_t level;                   /* 1200 Hz amplitude, 1..100 (% of full scale), 0 = 40 */
    int32_t space_db10;               /* 2200 Hz against 1200 Hz in 0.1 dB, -60..60 */
    uint16_t clear_ms;                /* the channel clear (no DCD) this long before keying */
    uint32_t max_ms;                  /* 0 = the sound's length and a margin; at most 30000 */
    uint32_t give_up_ms;              /* 0 = 10000 */
};
/* from ui.tick, touch.event, key.event or key.filter: the SDK's transmit request for the voice
 * memory (ic_tx_request, IC_TX_VOICE), with the library's sound in place of the memory's and DCD
 * as the channel-busy mark while it waits. > 0: the request's handle (ic_tx_state_of, ic_tx_end);
 * < 0: as ic_tx_request, or IC_TX_E_ARG. The library ends the transmission after the sound. */
int ic_afsk_send(const struct ic_afsk_send *s);

/* the FCS of AX.25 / HDLC (x^16 + x^12 + x^5 + 1, reflected, start 0xFFFF, inverted), e.g. for tests */
uint16_t aprs_fcs(const uint8_t *p, uint32_t n);

#endif
