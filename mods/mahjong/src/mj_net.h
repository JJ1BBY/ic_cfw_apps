/* SPDX-License-Identifier: MIT */
/* Four stations play one game over a shared simplex data channel (the D-STAR slow data of the
 * DV mode, later) and 
 * Portable C like the engine: no malloc, no floating point, no libc beyond memcpy/memset.
 * The same file runs on the PC (a simulated channel), in the emulator and on the radio; only
 * the link (send, receive, clock, "the air is busy") changes. It never keys a transmitter: it
 * hands a line to link->send, and the link decides whether it may go out now. */
#ifndef MJ_NET_H
#define MJ_NET_H
#include <stdint.h>
#include "mj.h"

#define MJN_VERSION 2   /* 2: every station carries its own tag next to its call sign (stations with the same call) */
#define MJN_TAG 0x7FFFu   /* a tag: 15 bits, 3 characters on the air, never 0 */
#define MJN_MAXLINE 200   /* the longest line (a hand start with the wall seeds, rules and chain) */
#define MJN_CALL 8        /* characters of a callsign */

typedef struct {
    /* hand one line to the air, sent `copies` times back to back in one transmission.
     * 0 = taken, 1 = not now (the channel is busy, another transmission waits...); try again later */
    int (*send)(void *ctx, const char *line, int len, int copies);
    /* one received line (CR/LF removed) into buf: its length, 0 if none waits */
    int (*recv)(void *ctx, char *buf, int max);
    uint32_t (*now_ms)(void *ctx);
    /* 1 while another station's DV signal is being received or this station sends voice:
     * every time limit stands still meanwhile (the plan's 5.10) */
    int (*air_busy)(void *ctx);
    /* how the last line taken by send went: 0 still waits or is on the air, 1 sent, -1 the radio
     * refused it (0 pointer: not known, taken as sent). Only the chat asks (mj_chat.h) */
    int (*tx_result)(void *ctx);
    void *ctx;
} mjn_link;

enum { MJN_HOST, MJN_GUEST, MJN_WATCH };   /* roles */

/* table options: the host chooses them; they travel in the table message and the hand starts */
enum {
    MJN_O_WATCH_HANDS = 1 << 0,  /* hand starts carry the wall seeds and rules: an onlooker sees all hands */
    MJN_O_CALLERS_ONLY = 1 << 1, /* only the stations that can call answer a discard (else all three) */
};

enum {  /* states */
    MJN_S_IDLE, MJN_S_RECRUIT, MJN_S_JOINING, MJN_S_SETUP, MJN_S_PLAY, MJN_S_OVER, MJN_S_ABORT,
    MJN_S_OUT,   /* this station's record differs from the others: it stopped, the CPU plays its seat */
};

enum {  /* events to the application */
    MJN_E_ACTION,     /* seat, action: applied to the game (also the CPU's for an absent seat) */
    MJN_E_HAND_END,   /* the hand is over (the game is in MJ_PH_HAND_OVER): digest of it */
    MJN_E_HAND_START, /* a new hand was dealt (the onlooker: it can follow from here) */
    MJN_E_SUBST,      /* seat: the CPU plays it from now (it fell silent) */
    MJN_E_BACK,       /* seat: a person plays it again */
    MJN_E_GAME_OVER,
    MJN_E_ABORT,      /* the records differ (or a second station left): stopped */
    MJN_E_WATCH_LOST, /* the onlooker missed a message: shows nothing until the next hand start */
    MJN_E_OUT,        /* this station stopped (MJN_S_OUT); seat: the reason */
    MJN_E_JOIN_REQ,   /* the host: a station asked to join a game under way (req_call) */
    MJN_E_REFUSED,    /* a guest: the table began without this station */
};

typedef void (*mjn_event_fn)(void *ctx, int event, int seat, const mj_action *a, const uint8_t *digest);

typedef struct { uint8_t type, kind, t1, t2; } mjn_mk;   /* t1, t2: the hand tiles of a chi or pon */
typedef struct {            /* what an onlooker without the wall keeps of a hand */
    uint8_t river[4][MJ_RIVER], nriver[4];
    mjn_mk meld[4][4];
    uint8_t nmeld[4];
    uint8_t resp_d;         /* discarder of the round being answered */
    uint8_t kakan_seat, kakan_idx, pend_type, pend_seat, pend_kind, ron, pend_t1, pend_t2;
    uint8_t round, kyoku, dealer, honba, sticks;   /* from the hand start */
    int32_t score[4];
} mjn_light;

#define MJN_RING 1024
#define MJN_PEND 4
#define MJN_CTRL 2

typedef struct {
    mjn_link link;
    mjn_event_fn event;
    void *event_ctx;
    mj_game *g;
    mj_rules rules;
    uint8_t role, state, opts, me;     /* me: my index in the callsign list; seat below */
    uint8_t seat;                      /* my seat, 0xFF for an onlooker */
    uint16_t table;                    /* 10 bits */
    char call[4][MJN_CALL + 1];        /* the table's callsigns in table-message order */
    uint16_t tag[4];                   /* and their tags: a station is its call sign and its tag */
    uint8_t ncall;
    uint8_t rnd[16];                   /* my 128-bit random */
    uint8_t rands[4][16], commit[4][17];
    uint8_t seat_of[4], call_of[4];
    uint8_t subst;                     /* seats the CPU plays */
    uint8_t back_heard;                /* seats whose return request was heard after their substitution */
    uint8_t rules_hash[3];             /* 20 bits used */
    /* the record */
    uint16_t next;                     /* seq of the next message of the record */
    uint8_t chain[32];
    uint8_t chain_ok;                  /* the chain is known (an onlooker: from its first hand start) */
    uint8_t pst, resp_i, resp_d, nresp, resp_seat[3];
    uint8_t end_i;
    /* time: ms that count (not while the air is busy) */
    uint32_t clk, last_now, wait_since, ask_since, last_q, next_join, last_recruit, back_last;
    uint32_t gap_since, alt_at;
    uint16_t alt_seq, impl_seq;
    uint32_t impl_at;
    uint8_t resent, nudged, asking, back_pending, alt_on, gap_on, suspect_on, lost;
    uint16_t suspect, lost_from;
    uint32_t suspect_at;
    uint8_t x_seen;
    uint8_t cpu;                       /* seats without a station: the CPU plays them all game */
    uint8_t refused;                   /* a guest: the table began without it */
    char req_call[MJN_CALL + 1];       /* the host: the last station that asked to join */
    uint16_t req_tag;
    uint32_t req_at, n_req;                    /* seats that said they stopped (X): the CPU takes them at their next turn */
    uint8_t hold;                      /* the application: the person looks at a result (the hand start waits up to 8 s) */
    uint32_t heard[4];                 /* clk when a line from each station (by its who) was last heard */
    uint16_t ask_id;
    uint32_t rng;                      /* backoff jitter only */
    /* lines for resending: entries {seq lo, seq hi, who, len, text} */
    uint8_t ring[MJN_RING];
    uint16_t ring_head, ring_used;
    /* lines that came early */
    uint16_t pend_seq[MJN_PEND];
    uint8_t pend_len[MJN_PEND];
    char pend[MJN_PEND][MJN_MAXLINE];
    /* to send */
    uint16_t outq[8];
    uint8_t nout;
    char ctrl[MJN_CTRL][48];
    uint8_t ctrl_len[MJN_CTRL];
    /* onlooker */
    uint8_t watching;                  /* 0 not following, 1 light, 2 with the wall */
    uint8_t lost_notified;
    mjn_light light;
    uint16_t hand_no;
    /* counters (tests, the screen) */
    uint32_t n_rx, n_bad_crc, n_tx, n_resend, n_dup, n_chain_bad, n_auto, n_q, n_resync, n_err;
    uint32_t n_nudge, n_subst, n_back, n_lost, n_x, n_wrong_line;
    struct mjc *chat;                  /* the chat (mj_chat.h), 0: none */
} mjn;

void mjn_rules_pack(const mj_rules *r, uint8_t out[29]);
int mjn_rules_unpack(const uint8_t in[29], mj_rules *r);

/* g: the game the station plays (or the onlooker follows); rnd16: 128 random bits (players).
 * A host recruits, a guest answers a recruit with the same rules, an onlooker only listens. */
void mjn_init(mjn *n, int role, const mjn_link *link, mj_game *g, const mj_rules *r,
              const char *call, const uint8_t rnd16[16], int opts, mjn_event_fn ev, void *ev_ctx);
void mjn_poll(mjn *n);   /* call often (every 10..100 ms) */

/* the person at this station: how many choices wait now (0: nothing to decide), the choices,
 * the ms left before the station decides by itself (60 s for a turn, 10 s for a call) */
int mjn_need_choice(mjn *n, mj_action *acts, int max, uint32_t *ms_left, uint16_t *ask_id);
int mjn_choose(mjn *n, const mj_action *a);   /* 0 taken, -1 not now / not legal */
/* the host: begin with the stations heard so far (1..4); the CPU plays the empty seats */
int mjn_start_now(mjn *n);
/* the host: close the table (the others go back to listening) and recruit a new one */
int mjn_new_table(mjn *n);
/* whom the station waits for: a seat (a call index before the game), -1 none */
int mjn_waiting_for(const mjn *n);
/* the hand's digest: rivers and melds (what an onlooker can check) */
void mjn_digest_game(const mj_game *g, uint8_t out[32]);

#endif
