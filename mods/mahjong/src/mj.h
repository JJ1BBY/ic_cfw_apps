/* SPDX-License-Identifier: MIT */
/* Four-player Japanese riichi mahjong: engine (M1) and scoring (M2).
 * Portable C: no malloc, no floating point, no libc beyond memcpy/memset.
 * Written from general public knowledge of the rules. */
#ifndef MJ_H
#define MJ_H
#include <stdint.h>

/* ---- tiles ------------------------------------------------------------------
 * kind 0..33: 0-8 man 1-9, 9-17 pin 1-9, 18-26 sou 1-9,
 *             27 E, 28 S, 29 W, 30 N, 31 haku, 32 hatsu, 33 chun.
 * tile id 0..135: kind = id / 4, copy = id % 4.
 * A red five is copy 0..red[suit]-1 of 5m (16..19), 5p (52..55), 5s (88..91). */
#define MJ_NKIND 34
#define MJ_NTILE 136
#define MJ_NONE 0xFF
#define MJ_KIND(id) ((uint8_t)((id) >> 2))
#define MJ_E 27
#define MJ_HAKU 31
#define MJ_HATSU 32
#define MJ_CHUN 33

int mj_is_yaochu(int k);        /* terminal or honor */
int mj_dora_of(int indicator);  /* kind shown by a dora indicator kind */

/* ---- rules ------------------------------------------------------------------ */
/* 後付け: wins without riichi need yaku on every wait (no 片和了)
 * in all modes but MJ_ATO_ARI; the modes differ in when a call (pon, chi, daiminkan) is allowed. */
enum { MJ_ATO_ARI = 0,      /* 後付けあり: no restriction */
       MJ_ATO_NO_KATA = 1,  /* calls free */
       MJ_ATO_YAKUHAI = 2,  /* a call only when a yakuhai triplet is settled after it */
       MJ_ATO_NASHI = 3,    /* as 2, or the call leaves a tenpai hand with yaku on every wait */
       MJ_ATO_SAKI = 4 };   /* (default) 完全先付け, judged at the win; calls free (notes 4):
                             * open hand: the first call is part of a yaku, or a yakuhai triplet is in
                             * the closed part; every wait has yaku (not for closed tsumo, riichi, or a
                             * wait whose 4 copies the winner can all see); a hand that cannot win this
                             * way is noten at an exhaustive draw */

typedef struct {
    uint8_t east_only;       /* 1: 東風戦, 0: 東南戦 */
    uint8_t red[3];          /* red fives per suit (man, pin, sou), 0..4 */
    uint8_t kuitan;          /* 喰いタン */
    uint8_t atozuke;         /* MJ_ATO_* */
    uint8_t kiriage;         /* 切り上げ満貫 */
    uint8_t kazoe;           /* 13+ han = yakuman (else sanbaiman) */
    uint8_t double_yakuman;  /* 13-wait kokushi, junsei chuuren, suuankou tanki, daisuushii count 2 */
    uint8_t yakuman_stack;   /* several yakuman add up */
    uint8_t head_bump;       /* 頭ハネ: only the first in turn order wins on multiple ron */
    uint8_t triple_ron_draw; /* without head_bump: three ron = abortive draw */
    uint8_t bust_end;        /* the game ends when a player goes below 0 */
    uint8_t double_wind_fu;  /* fu of a pair that is both seat and round wind: 2 or 4 */
    uint8_t renchan_tenpai;  /* dealer keeps the seat on exhaustive draw when tenpai */
    uint8_t sticks_to_top;   /* riichi sticks left at the end go to first place */
    uint8_t agari_yame;      /* all-last: the game ends when the dealer keeps and is alone on top */
    int32_t start_points;    /* 27000 */
    int32_t return_points;   /* 30000: oka = 4 * (return - start) to first place */
    int32_t uma[4];          /* added to the final result by rank */
} mj_rules;
void mj_rules_default(mj_rules *r);

/* ---- scoring (M2) ----------------------------------------------------------- */
enum { MJ_M_CHI = 1, MJ_M_PON, MJ_M_MINKAN, MJ_M_ANKAN, MJ_M_KAKAN };
typedef struct { uint8_t type, kind; } mj_mk;   /* kind: lowest kind for chi */

enum { /* flags of mj_win_in */
    MJ_W_TSUMO = 1 << 0, MJ_W_RIICHI = 1 << 1, MJ_W_DRIICHI = 1 << 2, MJ_W_IPPATSU = 1 << 3,
    MJ_W_HAITEI = 1 << 4, MJ_W_HOUTEI = 1 << 5, MJ_W_RINSHAN = 1 << 6, MJ_W_CHANKAN = 1 << 7,
    MJ_W_TENHOU = 1 << 8, MJ_W_CHIIHOU = 1 << 9 };

typedef struct {
    uint8_t closed[MJ_NKIND]; /* closed tiles by kind, the winning tile included */
    uint8_t nmeld;
    mj_mk meld[4];
    uint8_t win;              /* kind of the winning tile */
    uint8_t seat_wind, round_wind; /* 0..3 = E S W N */
    uint16_t flags;           /* MJ_W_* */
    uint8_t ndora, nura;
    uint8_t dora_ind[5], ura_ind[5]; /* indicator kinds; ura counts only with riichi */
    uint8_t aka;              /* red fives in the hand */
} mj_win_in;

enum {
    MJ_Y_RIICHI, MJ_Y_IPPATSU, MJ_Y_TSUMO, MJ_Y_PINFU, MJ_Y_IIPEIKOU, MJ_Y_TANYAO,
    MJ_Y_HAKU, MJ_Y_HATSU, MJ_Y_CHUN, MJ_Y_SEATWIND, MJ_Y_ROUNDWIND,
    MJ_Y_HAITEI, MJ_Y_HOUTEI, MJ_Y_RINSHAN, MJ_Y_CHANKAN,
    MJ_Y_DRIICHI, MJ_Y_CHIITOI, MJ_Y_SANSHOKU, MJ_Y_ITTSU, MJ_Y_CHANTA, MJ_Y_TOITOI,
    MJ_Y_SANANKOU, MJ_Y_SANDOUKOU, MJ_Y_SANKANTSU, MJ_Y_SHOUSANGEN, MJ_Y_HONROUTOU,
    MJ_Y_RYANPEIKOU, MJ_Y_HONITSU, MJ_Y_JUNCHAN, MJ_Y_CHINITSU,
    MJ_Y_YAKUMAN_FIRST,
    MJ_Y_KOKUSHI = MJ_Y_YAKUMAN_FIRST, MJ_Y_KOKUSHI13, MJ_Y_SUUANKOU, MJ_Y_SUUANKOU_TANKI,
    MJ_Y_DAISANGEN, MJ_Y_SHOUSUUSHII, MJ_Y_DAISUUSHII, MJ_Y_TSUUIISOU, MJ_Y_CHINROUTOU,
    MJ_Y_RYUUIISOU, MJ_Y_CHUUREN, MJ_Y_CHUUREN9, MJ_Y_SUUKANTSU, MJ_Y_TENHOU, MJ_Y_CHIIHOU,
    MJ_Y_DORA, MJ_Y_URA, MJ_Y_AKA,
    MJ_Y_COUNT
};

#define MJ_MAXYAKU 20
typedef struct {
    uint8_t ok;        /* 1: a win with at least one yaku (dora do not count) */
    uint8_t han, fu;   /* han includes dora; fu after rounding */
    uint8_t yakuman;   /* multiple of yakuman, 0 for a normal hand */
    uint8_t limit;     /* 0 none, 1 mangan, 2 haneman, 3 baiman, 4 sanbaiman, 5 yakuman (kazoe too) */
    uint8_t nyaku;
    uint8_t yaku[MJ_MAXYAKU], yhan[MJ_MAXYAKU]; /* yhan: han, or yakuman multiple for yakuman */
    int32_t base;      /* basic points */
} mj_score;

typedef struct {
    int32_t ron;        /* paid by the discarder */
    int32_t tsumo_dealer; /* tsumo by a non-dealer: paid by the dealer */
    int32_t tsumo_other;  /* tsumo: paid by each non-dealer (by each player when the dealer wins) */
} mj_pay;

int mj_score_hand(const mj_rules *r, const mj_win_in *in, mj_score *out); /* returns out->ok */
void mj_payment(int32_t base, int dealer, int honba, mj_pay *out);
int32_t mj_pay_total(const mj_pay *p, int dealer, int tsumo); /* what the winner receives (no sticks) */
const char *mj_yaku_name(int y);   /* ASCII romaji (host/debug) */

/* ---- hand helpers ----------------------------------------------------------- */
int mj_agari(const uint8_t c[MJ_NKIND]); /* c holds 3n+2 tiles: standard, chiitoitsu or kokushi */
/* waits of a 3n+1 hand: bit k of w[k>>3]; kinds the player already holds all 4 of
 * (closed + meld counts in `own`) are left out. Returns the number of waits. */
int mj_waits(const uint8_t c[MJ_NKIND], const uint8_t own[MJ_NKIND], uint8_t w[5]);
#define MJ_WAIT_HAS(w, k) (((w)[(k) >> 3] >> ((k) & 7)) & 1)

/* ---- wall ------------------------------------------------------------------- */
void mj_sha256(const uint8_t *msg, uint32_t len, uint8_t out[32]);
void mj_chacha20_block(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t out[64]);
/* key = SHA-256(seed0..3 as 32-bit little endian), nonce = hand number (LE) + 8 zero bytes,
 * Fisher-Yates over ids 0..135 drawing 32-bit words from the ChaCha20 stream. */
void mj_wall_make(const uint32_t seeds[4], uint32_t hand_no, uint8_t wall[MJ_NTILE]);

/* ---- engine (M1) ------------------------------------------------------------ */
#define MJ_RIVER 40
enum { MJ_A_PASS, MJ_A_DISCARD, MJ_A_RIICHI, MJ_A_TSUMO, MJ_A_ANKAN, MJ_A_KAKAN, MJ_A_KYUSHU,
       MJ_A_RON, MJ_A_PON, MJ_A_CHI, MJ_A_MINKAN };
typedef struct {
    uint8_t type;   /* MJ_A_* */
    uint8_t tile;   /* discard / riichi / kakan tile id; for calls the discarded tile */
    uint8_t t1, t2; /* hand tiles used by chi and pon; ankan: t1 = kind */
} mj_action;

typedef struct {
    uint8_t type;      /* MJ_M_* */
    uint8_t from;      /* seat the tile came from (the owner for ankan) */
    uint8_t n;         /* 3 or 4 */
    uint8_t tiles[4];  /* tiles[0] is the called tile for chi/pon/minkan */
} mj_meld;

enum { MJ_RF_CALLED = 1, MJ_RF_RIICHI = 2, MJ_RF_TSUMOGIRI = 4 };

enum { MJ_PH_TURN, MJ_PH_CALL, MJ_PH_HAND_OVER, MJ_PH_GAME_OVER };
enum { MJ_END_TSUMO = 1, MJ_END_RON, MJ_END_EXHAUST, MJ_END_KYUSHU, MJ_END_TRIPLE_RON };

typedef struct {
    uint8_t type;        /* MJ_END_* */
    uint8_t nwin;
    uint8_t winner[3];
    uint8_t from;        /* discarder for ron */
    uint8_t win_tile;
    uint8_t tenpai;      /* bit mask on exhaustive draw */
    uint8_t dealer_keeps;
    int32_t delta[4];    /* score change of the hand, sticks included */
    mj_score score[3];
} mj_result;

typedef struct {
    mj_rules rules;
    uint32_t seeds[4];
    uint8_t wall[MJ_NTILE];
    uint8_t next, live_end, nrinshan, ndora, pending_dora, kans;
    uint8_t hand[4][14], nhand[4];
    mj_meld meld[4][4];
    uint8_t nmeld[4];
    uint8_t river[4][MJ_RIVER], rflag[4][MJ_RIVER], nriver[4];
    int32_t score[4];
    uint8_t round_wind, kyoku, dealer, honba, sticks;
    uint16_t hand_count;  /* hands dealt so far: the wall nonce */
    uint8_t riichi[4];    /* 0, 1 riichi, 2 double riichi */
    uint8_t ippatsu[4], fresh[4], fur_temp[4], fur_riichi[4];
    uint8_t any_call;
    uint8_t waits[4][5];  /* waits of each 13-tile hand */
    uint8_t phase, turn, need, got;
    mj_action resp[4];
    uint8_t drawn;        /* tile drawn this turn, MJ_NONE after a call */
    uint8_t rinshan_now;  /* the turn's tile came from the dead wall */
    uint8_t ban[2];       /* kuikae: kinds that may not be discarded after a call */
    uint8_t call_kakan;   /* MJ_PH_CALL is for chankan */
    uint8_t last_tile, last_from;
    uint8_t riichi_pending; /* seat declaring riichi with the last discard, or MJ_NONE */
    mj_result result;
} mj_game;

typedef struct {
    uint8_t seat;
    uint8_t hand[14], nhand;
    uint8_t drawn;
    mj_meld meld[4][4];
    uint8_t nmeld[4];
    uint8_t river[4][MJ_RIVER], rflag[4][MJ_RIVER], nriver[4];
    int32_t score[4];
    uint8_t riichi[4];
    uint8_t dora_ind[5], ndora;
    uint8_t round_wind, kyoku, dealer, honba, sticks, live_left;
    uint8_t phase, turn, last_tile, last_from;
} mj_view;

void mj_game_init(mj_game *g, const mj_rules *r, const uint32_t seeds[4]); /* deals the first hand */
/* deals hand number hand_no (the wall nonce) of a game already under way, from the state the
 * hand starts with (an onlooker that starts listening in the middle, mj_net.c) */
void mj_game_resume(mj_game *g, const mj_rules *r, const uint32_t seeds[4], uint16_t hand_no,
                    uint8_t round_wind, uint8_t kyoku, uint8_t dealer, uint8_t honba, uint8_t sticks,
                    const int32_t score[4]);
int mj_legal(const mj_game *g, int seat, mj_action *out, int max); /* 0 if the seat has nothing to do */
int mj_submit(mj_game *g, int seat, const mj_action *a);           /* 0 ok, -1 not legal */
void mj_next_hand(mj_game *g);                                     /* after MJ_PH_HAND_OVER */
void mj_get_view(const mj_game *g, int seat, mj_view *v);           /* own hand + public info only */
int mj_live_left(const mj_game *g);
/* final standing: rank[i] = seat in place i; result[seat] = points - return + oka + uma.
 * Ties: the seat nearer the starting dealer (seat 0) in seat order ranks higher. */
void mj_final(const mj_game *g, uint8_t rank[4], int32_t result[4]);

/* ---- players ---------------------------------------------------------------- */
typedef struct mj_player {
    int (*choose)(struct mj_player *self, const mj_view *v, const mj_action *acts, int n);
    uint32_t state;
} mj_player;
void mj_random_player(mj_player *p, uint32_t seed); /* picks any legal action at random */
/* M3 (mj_cpu.c): the rule-based CPU */
int mj_shanten(const uint8_t c[MJ_NKIND], int nmeld);   /* -1 = complete (3n+2 tiles), 0 = tenpai */
int mj_cpu_choose(const mj_view *v, const mj_action *acts, int n);
void mj_cpu_player(mj_player *p);

#endif
