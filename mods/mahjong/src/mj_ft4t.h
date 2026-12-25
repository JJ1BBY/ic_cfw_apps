/* SPDX-License-Identifier: MIT */
/* The FT4 table: four stations play one game over FT4, one 71-bit
 * message a station a 7.5 s slot, each station on its own tone.
 * Portable C like the engine; the radio part (MJFT4.ICP) and the PC simulation
 * (tests/host/mj_ft4_sim.c) drive it the same way: at each slot's start ask what to send, at its
 * end hand over what was heard. A station that sends cannot hear in that slot.
 *
 * How the game goes on: the record is a list of entries, each sent
 * by the one station whose turn it is (ACT: the seat to move; DECIDE: after a discard, the deciding
 * station, with every seat's answer), numbered 0, 1, 2... Seats without a station are played by
 * the CPU on every station alike and send nothing. A station that misses something asks for it
 * (RESEND) in its own slot (the slot number mod the stations = its order), and the one who has it
 * sends it again. An onlooker asks too, on its own tone in any slot, its call sign first
 *. */
#ifndef MJ_FT4T_H
#define MJ_FT4T_H
#include <stdint.h>
#include "mj.h"
#include "mj_ft4.h"

#define MJT_LOG 64           /* entries kept (the sequence number is 6 bits) */
#define MJT_CALL 11          /* call sign characters */
#define MJT_PEND 16          /* entries kept that came before the ones they follow (an onlooker catching up: 4 were too few) */
#define MJT_ID_SOON 48       /* identification: my call sign in a free text after 48 slots (6 min) while the record */
                             /* waits on me (nothing new comes then: being deaf costs nothing), */
#define MJT_ID_EVERY 72      /* after 72 (9 min) in my own slot, */
#define MJT_ID_LATE 76       /* in any slot after 76 (9.5 min): within the 10 minutes */

enum { MJT_IDLE, MJT_RECRUIT, MJT_JOINING, MJT_SETUP, MJT_PLAY, MJT_OVER, MJT_BAD };

/* a choice for a seat this station plays (its person, through a call reservation; the CPU in tests):
 * the index of acts, or -1 = not decided yet (asked again at the next slot) */
typedef int (*mjt_choose_fn)(void *ctx, const mj_game *g, int seat, const mj_action *acts, int n);
/* events for the screen, the same numbers and form as the FM and DV tables' (mj_net.h MJN_E_*):
 * d = the record's chain (32 bytes) */
enum { MJT_E_ACTION = 0, MJT_E_HAND_END = 1, MJT_E_HAND_START = 2, MJT_E_GAME_OVER = 5, MJT_E_ABORT = 6,
       MJT_E_WATCH_LOST = 7 };   /* ABORT with seat 'N': the host closed the table (a new one comes) */
#define MJT_WATCH 2          /* mjt_init's host: an onlooker (hears everything; asks again for what it missed) */
/* the audio ranges (the owner's idea 2026-12-22): a table keeps to one of three
 * in the 300-2700 Hz a radio passes, its stations' tones by order 125 Hz apart, the 5th an onlooker's; a
 * station receives its table's range only (the receiver's memory) */
#define MJT_NREG 3
#define MJT_HZ(r, o) (450.0f + 700.0f * (float)(r) + 125.0f * (float)(o))
#define MJT_RX_LO(r) (MJT_HZ(r, 0) - 60.0f)
#define MJT_RX_HI(r) (MJT_HZ(r, 4) + 120.0f)
#define MJT_LOST 16          /* slots without the host heard: look for it in the other ranges */
#define MJT_MOVE 6           /* the pause message's reason: the host takes the table to another range (25-26) */
#define MJT_WATCH_FAR 24     /* an onlooker this many entries behind: lost (the others keep their last 32) */
#define MJT_THINK 5          /* the pause message's reason: my person thinks (the record's count and chain in it) */
#define MJT_CLOSE 4          /* the pause message's reason: the host closed the table */
typedef void (*mjt_event_fn)(void *ctx, int event, int seat, const mj_action *a, const uint8_t *d);

typedef struct {
    uint8_t host, state, nst, order, seat, want_nst;   /* nst: stations at the table; order: mine (0 = host) */
    uint8_t watch, closing;                   /* an onlooker (order, seat 0xFF); the host: close at the next slot */
    uint8_t call_skip;                        /* the host: this round of calling left out (by chance) */
    uint8_t close_left;                       /* the host: "closed" said again for the old table (while calling) */
    uint16_t old_table;
    uint16_t table, tag, myid, rules_hash;             /* rules_hash: 16 of the 24 bits, for joins */
    uint32_t rules24;
    char call[MJT_CALL + 1];
    uint16_t id[4];                           /* the table's stations by order (12-bit ids) */
    uint8_t seat_of[4], order_of[4];          /* order -> seat, seat -> order (0xFF: the CPU) */
    mj_rules rules;
    mj_game *g;
    mjt_choose_fn choose;
    void *ctx;
    mjt_event_fn event;
    void *event_ctx;
    uint32_t rng;
    /* joining */
    uint32_t join_at;
    uint8_t join_o;                           /* the tone (as an order) it asks on */
    uint8_t join_text_sent;
    uint8_t formed;                           /* the table plays without me (its setting up heard): JOINs since */
    /* setting up: the 49-bit commitments and the two 49-bit halves of each order's random */
    uint8_t commit[4][7], reveal[4][2][7];
    uint8_t have_commit, have_reveal[2];      /* bit masks by order */
    uint8_t sent_commit, sent_reveal;         /* mine: sent (once; then only on request) */
    uint8_t mine[2][7];                       /* my random */
    /* the record */
    uint16_t have;                            /* entries held: 0..have-1 */
    mjf_msg log[MJT_LOG];
    uint8_t chain[32];
    mjf_msg pend[MJT_PEND];
    uint8_t pend_seq[MJT_PEND];
    uint16_t pend_ok;
    /* the discard being answered (the ACT entry ans_for) */
    uint16_t ans_for;
    uint8_t ans_got;                          /* seats whose answers are known */
    mj_action ans[4];
    uint8_t my_ans_for_valid;
    mjf_msg my_ans;
    /* what to send next: a new frame, a resend asked for, a request of mine */
    uint8_t ask_alt;                          /* the host setting up: the table line instead of the next request */
    uint8_t nout, out_again, ask_skip;        /* ask_skip: my next request left out (by chance, after one) */
    mjf_msg out[4], again_msg;                /* new frames in order; one asked for again */
    uint32_t slot, quiet;                     /* slots since anything new came */
    uint8_t adj;                              /* my slot number + adj = the host's, mod 12 (from its table line and
                                               * rules line: "my own slot" is then the same slot for all the table) */
    /* identification: my call sign's last free text (CQ MJ X, X MJ); the others' call signs heard so
     * (by order: the host's from its CQ, the others' from their identification on their tones) */
    uint32_t id_slot;
    uint8_t end_id;                           /* the game over: my call sign sent once more */
    /* an onlooker's asking (2026-12-22, the owner: B): its own tone, no slot of its own, at most once
     * in 3-6 slots; its call sign before its first message and again as a station's (ID_EVERY, LATE) */
    uint32_t w_next;                          /* the first slot it may send in */
    uint8_t w_tx, w_behind, w_rot;            /* it has sent; something newer than mine heard; the helper asked */
    /* a person thinking (the owner's requirement 2026-12-22): mine says so in
     * my slot; the others, hearing it twice, send the last entries again in theirs instead of asking blindly */
    uint8_t thinking;                         /* my person has not chosen yet (the record waits on me) */
    uint8_t think_seat, think_run, relay_k;   /* the thinking seat heard; its THINKs in a row; the next to relay */
    uint16_t think_have;                      /* the record's count in its THINK */
    uint32_t think_slot;                      /* when heard */
    uint32_t n_think, n_relay, n_chain_diff;  /* counters (tests): sent, relayed, a THINK's chain not mine */
    /* other tables on this frequency (the owner's requirement 2026-12-22) */
    uint8_t hold;                             /* the host: 1 listening before calling, 4 slots in a free range; */
    uint8_t hold_n;                           /* ranges found taken; 2 all are: its person decides (mjt_go) */
    uint32_t hold_at, call_at;                /* call_at: when the calling began */
    uint8_t region, move_to, move_left, stay; /* my range; the next one (0xFF none), said so many times more; */
                                              /* stay: its person called in a taken range, no moving about */
    uint8_t bother;                           /* the host: slots with another table heard in my range */
    uint32_t moved_at, host_slot;             /* a guest, an onlooker: when its table was heard last */
    uint32_t scan_at; uint8_t scanned, scan_more;   /* looking for a table: this range since, ranges done, longer */
    uint8_t home;                             /* looking for my host: the range I was in */
    uint8_t n_move, n_lost;                   /* counters (tests): moves, times the host was looked for */
    uint16_t other_table, n_other;            /* the last other table heard (0: its number unknown), how often */
    uint32_t other_slot;
    char other_call[MJT_CALL + 1];            /* its host's call sign, when heard */
    uint16_t host_hash;                       /* my table's host's call sign hash (in its rules line) */
    uint16_t cand_table[4], cand_hash[4];     /* a guest, an onlooker: the tables heard calling (rules line, CQ) */
    char cand_call[4][MJT_CALL + 1];
    uint8_t cand_region[4], cand_adj[4];      /* its range; its slot number against mine (adj) */
    uint8_t ncand, picked;                    /* two or more: its person picks one (mjt_pick) */
    char calls[4][MJT_CALL + 1];
    /* counters (tests) */
    uint32_t n_tx, n_rx, n_again, n_req, n_chk_bad, n_bad, n_dup, n_entries;
    uint8_t why;                              /* the first reason for MJT_BAD (tests) */
} mjt;

/* Is my tone in use? (the common transmit rules: a busy channel is not sent on; as FT8's near_busy.) What was heard
 * in the last slot of each parity: a station near my tone there sends in the next one of that parity too, most
 * likely. My own table's stations are 125 Hz apart and count when nearer to my tone than to the next one; everybody
 * else (another table, an ordinary FT4 contact) when its signal, 83 Hz wide, would lie on mine. What the receiver
 * could not decode is not known. A slot I sent in (deaf) leaves what was heard before it. */
#define MJT_AIR 12
typedef struct { float hz[2][MJT_AIR]; uint8_t n[2], mine[2][MJT_AIR]; } mjt_air;
/* a message's table number: mjf_get(m, 0, 10), which is in the part (the module's side calls these two) */
static inline uint16_t mjt_table_of(const mjf_msg *m) { return (uint16_t)((m->b[0] & 0x7Fu) << 3 | m->b[1] >> 5); }
static inline void mjt_air_heard(mjt_air *a, uint32_t slot, uint16_t table, const mjf_msg *ms, const float *m_hz, int n,
                                 const float *text_hz, int ntext)
{
    const uint32_t p = slot & 1u;
    int i, k = 0;
    for (i = 0; i < n && k < MJT_AIR; i++) { a->mine[p][k] = table && mjt_table_of(&ms[i]) == table; a->hz[p][k++] = m_hz[i]; }
    for (i = 0; i < ntext && k < MJT_AIR; i++) { a->mine[p][k] = 0; a->hz[p][k++] = text_hz[i]; }
    a->n[p] = (uint8_t)k;
}
static inline int mjt_air_busy(const mjt_air *a, uint32_t slot, float hz)
{
    const uint32_t p = slot & 1u;
    int i;
    for (i = 0; i < a->n[p]; i++) {
        const float d = a->hz[p][i] - hz, near = a->mine[p][i] ? 62.0f : 90.0f;
        if (d < near && d > -near) return 1;
    }
    return 0;
}

/* my call sign, when the slot it was made for was not sent after all: kept before each mjt_send, put back = still owed */
typedef struct { uint32_t slot; uint8_t end, join; } mjt_id;
static inline mjt_id mjt_id_keep(const mjt *t) { mjt_id k = { t->id_slot, t->end_id, t->join_text_sent }; return k; }
static inline void mjt_id_owed(mjt *t, mjt_id k) { t->id_slot = k.slot; t->end_id = k.end; t->join_text_sent = k.join; }

void mjt_init(mjt *t, int host, int want_nst, const char *call, const uint8_t rnd16[16], const mj_rules *r,
              mj_game *g, mjt_choose_fn choose, void *ctx);
void mjt_events(mjt *t, mjt_event_fn fn, void *ctx);
/* the host: begin with the stations joined so far (the CPU plays the empty seats) */
void mjt_start_now(mjt *t);
/* the host: close this table (the others hear it) and call for a new one */
void mjt_new_table(mjt *t);
/* the host: another table heard before calling (hold 2): listen again (the radio moved: again 1) or call */
void mjt_go(mjt *t, int again);
/* a guest or an onlooker: the table to join or watch, of the ones heard calling (cand_*) */
void mjt_pick(mjt *t, int i);
/* the slot's start: 1 and the message (or the text, *is_text) to send now, 0 = listen; *hz: the tone;
 * either way region is the range to receive in this slot */
int mjt_send(mjt *t, uint32_t slot, mjf_msg *m, char text[40], int *is_text, float *hz);
/* the slot's end: the messages and texts heard in it (m_hz, text_hz: their tones) */
void mjt_heard(mjt *t, const mjf_msg *m, const float *m_hz, int n, const char *const *texts, const float *text_hz, int ntext);
#endif
