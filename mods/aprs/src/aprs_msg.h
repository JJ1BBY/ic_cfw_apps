/* SPDX-License-Identifier: MIT */
/* APRS messages: the rules as plain C, no SDK, no radio. The caller
 * gives the packets heard (already read by aprs_parse) and the time in seconds, asks what to
 * send next, and says when it went on the air. Tested on a PC (tests/test_aprs_msg.py).
 *
 * From APRS Protocol Reference 1.0.1, chapter 14 (TAPR Publication 99-4):
 *   a message: ":ADDRESSEE:text{number" - the addressee 9 characters, padded with spaces; the
 *     text up to 67 printable ASCII characters, none of | ~ {; the number up to 5 letters or
 *     digits, optional;
 *   a message without a number is not acknowledged; one with a number is sent again and again
 *     until its acknowledgement comes, it is cancelled, or it times out;
 *   an acknowledgement: ":ADDRESSEE:ack" and the number; a rejection: "rej" and the number;
 *   every copy of a message received is acknowledged, but acknowledgements of the same message
 *     are at least 30 s apart (digipeaters drop a repeated packet within 30 s);
 *   only messages addressed to the station itself are acknowledged (not groups).
 * Our own choices (the chapter gives no numbers): a message is sent at most 5 times, 30, 60,
 * 120 and 240 s after the one before (never under 30 s, for the same reason as the acks), and
 * given up 240 s after the fifth; a copy with the same sender, number and text as one already
 * kept is the same message (shown once, acknowledged again); without a number, a copy within
 * 60 s is the same message; we never send a rejection. */
#ifndef APRS_MSG_H
#define APRS_MSG_H
#include <stdint.h>

#define MSG_TEXT 67u
#define MSG_KEEP 12u                        /* messages kept (both directions), the oldest goes */
#define MSG_ACKS 6u                         /* acknowledgements owed or sent lately */
#define MSG_TRIES 5u
#define MSG_INFO 80u                        /* an information field: 1 + 9 + 1 + 67 + 1 + 5 */
#define MSG_ACK_GAP 30u                     /* s between two acknowledgements of the same message */

enum { MSG_IN, MSG_QUEUED, MSG_SENT, MSG_ACKED, MSG_REJECTED, MSG_GAVE_UP, MSG_CANCELLED };
/* aprs_msg_heard */
enum { MSG_H_NOT_MINE, MSG_H_NEW, MSG_H_AGAIN, MSG_H_ACK, MSG_H_REJ, MSG_H_STRAY };

struct aprs_msg_item {
    char peer[10];                          /* who it came from, or who it goes to */
    char id[6];                             /* the number, "" = none */
    char text[MSG_TEXT + 1u];
    uint8_t state;                          /* MSG_IN: received; the others: ours */
    uint8_t tries;                          /* times sent */
    uint8_t unread;
    uint8_t hh, mm;                         /* the caller's clock when it came or was written */
    uint32_t t;                             /* s: received, or sent last */
    uint32_t t_next;                        /* ours: when to send again, or give up */
};

struct aprs_msg_ack {
    char peer[10], id[6];
    uint32_t t_sent;                        /* the last one on the air */
    uint8_t used, due, sent_once;
};

struct aprs_msg {
    char my[10];                            /* our call sign, upper case; "": nothing is ours */
    uint32_t next_no;                       /* the next message number (1..99999) */
    uint32_t n;                             /* items in use; item 0 is the oldest */
    uint32_t gen;                           /* changes with every change */
    uint32_t unread;
    struct aprs_msg_item item[MSG_KEEP];
    struct aprs_msg_ack ack[MSG_ACKS];
};

/* first_no: where the numbers start (the caller takes it from its clock, so that a restart
 * does not begin at 1 again) */
void aprs_msg_init(struct aprs_msg *m, const char *mycall, uint32_t first_no);
/* a message packet heard (aprs_parse kind MESSAGE): from "JA1ABC-9"; to: the addressee without
 * its padding; text and its length; id: the number or ""; ack: 0 a message, 1 ack, 2 rej.
 * Returns MSG_H_*. */
int aprs_msg_heard(struct aprs_msg *m, const char *from, const char *to, const char *text, uint32_t text_len,
                   const char *id, int ack, uint32_t now, uint32_t hh, uint32_t mm);
/* 1 = the text can be sent (1..67 characters, printable, none of | ~ {) */
int aprs_msg_text_ok(const char *text);
/* 1 = a call sign we can address: 1..6 letters or digits, then "-1".."-15" or nothing */
int aprs_msg_call_ok(const char *call);
/* a new message of ours; the item's index, or -1 (no call sign of ours, a bad addressee or
 * text) */
int aprs_msg_new(struct aprs_msg *m, const char *to, const char *text, uint32_t now, uint32_t hh, uint32_t mm);
/* stop sending item i again; 1 = it was waiting */
int aprs_msg_cancel(struct aprs_msg *m, uint32_t i);
void aprs_msg_read(struct aprs_msg *m, uint32_t i);
/* what should go on the air now, acknowledgements first: the information field into out
 * (MSG_INFO bytes, 0-ended), its length, and a token for aprs_msg_sent; 0 = nothing now.
 * Asking does not change anything: a caller that cannot send now asks again later. */
uint32_t aprs_msg_next(struct aprs_msg *m, uint32_t now, char *out, uint32_t *token);
/* the field of that token went on the air */
void aprs_msg_sent(struct aprs_msg *m, uint32_t token, uint32_t now);
/* every now and then: messages that got no acknowledgement in time are given up */
void aprs_msg_tick(struct aprs_msg *m, uint32_t now);
/* sending is off: acknowledgements owed are not sent later (a station that cannot send does
 * not acknowledge; the sender sends again and gets one then) */
void aprs_msg_drop_acks(struct aprs_msg *m);
/* 1 = something of ours still waits to be sent or acknowledged */
int aprs_msg_busy(const struct aprs_msg *m);

#endif
