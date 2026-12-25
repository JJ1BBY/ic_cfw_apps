/* SPDX-License-Identifier: MIT */
/* After your riichi, a turn with nothing to choose is played by itself: the drawn tile is discarded
 * (the owner, 2026-12-25). Never before the riichi, and never where a win or a
 * closed kan can be chosen: there the game stops and asks. The person can stop it at any time (off). */
#ifndef MJ_AUTO_H
#define MJ_AUTO_H
#include "mj.h"

typedef struct {
    uint8_t off;             /* the person stopped it: until the next riichi, or started again */
    int32_t done;            /* the table's question answered last (-1 none): one question, one answer */
    uint32_t at;             /* when the turn began, or the person last touched something (ticks) */
} mj_auto;

/* a, n: what mj_legal (or the table over the air) gave this seat; 1 = the one choice is the drawn tile */
static inline int mj_auto_discard(const mj_game *g, int seat, const mj_action *a, int n)
{
    return n == 1 && a[0].type == MJ_A_DISCARD && g->phase == MJ_PH_TURN && g->turn == seat && g->riichi[seat]
        && g->drawn != MJ_NONE && a[0].tile == g->drawn;
}

/* called at every step: not in riichi (a new hand, a new table) = as at the start */
static inline void mj_auto_hand(mj_auto *u, const mj_game *g, int seat)
{
    if (!g->riichi[seat]) { u->off = 0; u->done = -1; }
}

/* 1 = discard a[0] now. id: the table's question (alone: -1, the engine takes the answer at once); a table that
 * takes its answer later goes on asking, with the same id. wait: ticks the drawn tile stays in sight */
static inline int mj_auto_now(mj_auto *u, const mj_game *g, int seat, const mj_action *a, int n, int32_t id,
                              uint32_t now, uint32_t wait)
{
    if (u->off || !mj_auto_discard(g, seat, a, n) || (id >= 0 && id == u->done) || now - u->at < wait) return 0;
    u->done = id;
    return 1;
}
#endif
