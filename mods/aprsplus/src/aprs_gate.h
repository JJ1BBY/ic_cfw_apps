/* SPDX-License-Identifier: MIT */
/* APRS PLUS B4: a receive-only IGate's rules, plain C: which packets
 * heard on the radio go to APRS-IS, and the line they go as. From the public APRS-IS pages
 * (aprs-is.net IGateDetails, q, Connecting):
 *   not gated: control not 0x03 or PID not 0xF0 (aprs_ax25_parse refuses those already);
 *   TCPIP, TCPXX, NOGATE or RFONLY in the path; a generic query (data type '?');
 *   a third-party packet ('}') whose inner header has TCPIP or TCPXX;
 *   a third-party packet without them: the RF header and the '}' are taken off and the
 *   inner packet is gated;
 *   the path is not changed but for ",qAO,IGATECALL" at its end (qAO: a receive-only IGate);
 *   a line is at most 512 bytes with CR LF.
 * Our own choices (the pages give none): a packet with CR, LF or NUL inside its data is not
 * gated (CR and LF at its very end are taken off: many trackers end with CR); the same packet
 * (source, destination without SSID, data) within 30 s is gated once (as the servers' own
 * duplicate window); our own call sign is not gated (the module also decodes the radio's own
 * transmit audio). */
#ifndef APRS_GATE_H
#define APRS_GATE_H
#include <stdint.h>
#include "../../aprs/src/aprs_ax25.h"

enum { GATE_OK, GATE_QUERY, GATE_NOGATE, GATE_3RD_NET, GATE_3RD_BAD, GATE_CTRL, GATE_LONG, GATE_DUP, GATE_OWN,
       GATE_EMPTY, GATE_N };

#define APRS_GATE_DUPS 32u

struct aprs_gate {
    char call[10];                            /* the IGate's call, upper case */
    uint32_t dup_hash[APRS_GATE_DUPS], dup_t[APRS_GATE_DUPS], dup_n;
    uint32_t count[GATE_N];                   /* by reason */
};

void aprs_gate_init(struct aprs_gate *g, const char *call);
/* a frame heard (aprs_ax25_parse 0), now in seconds: the line for APRS-IS without CR LF in
 * out (512 bytes) and its length, or 0 (the reason in count[]) */
uint32_t aprs_gate_line(struct aprs_gate *g, const struct aprs_ax25 *x, uint32_t now_s, char *out,
                        uint32_t max);

#endif
