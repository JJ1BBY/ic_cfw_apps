/* FT8 / FT4 transmit, MIT.
 * A message is queued for the next slot of one parity (0 = the slots starting
 * at second 0/30 in FT8, 0/15/30/45 in FT4; 1 = the others). At that slot boundary, or up to 1.5 s later
 * if the message is queued late (the decode of the other side's slot ends
 * just after the boundary), the radio's own voice TX of memory T<tx_channel>
 * is asked for through the SDK's transmit request (ic_tx_request, SDK 0.2: the SDK keys the
 * radio's own voice TX, which does all its checks, and stops it at the end, at 16 s at most,
 * or when FT8 is taken out), its audio is
 * replaced through "audio.tx" with the FT8 signal starting 0.5 s into the slot
 * (or at once, if started later), and the voice TX is stopped when the
 * signal has ended. The memory needs a file of at least 14 s: one that long
 * is used as it is; a shorter recording is copied aside (C:\IC-705\FT8VTX.BAK)
 * and an empty memory filled, with 14.5 s of silence (8 kHz, 16-bit, mono, as
 * the radio records), and both are put back when FT8 stops (or at the next
 * start, after a power cut: the marker C:\IC-705\FT8VTX.INF). Nothing here
 * touches the transmit frequency. */
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "ic705.h"
#include "ic705_band.h"
#include "ic705_radio.h"
#include "ft8/constants.h"
#include "ft8/encode.h"
#include "ft8/message.h"
#include "ft8_shared.h"

#define FS 8000u
#define START (FS / 2u)                   /* 0.5 s into the slot (FT4: [G], not checked) */

/* the mode: FT8 1280 samples per symbol (0.16 s), 79 symbols, 8 tones 6.25 Hz
 * apart, BT 2; FT4 384 (0.048 s), 105 symbols, 4 tones 20.83 Hz apart, BT 1 */
static uint32_t ft4, NSPS = 1280u, NN = FT8_NN, NWAVE = FT8_NN * 1280u, HALF = 1920u, LATE = FS * 3u / 2u;
static float tone_hz = 6.25f;

static uint8_t tones[FT4_NN], pend_tones[FT4_NN];
static char pend_text[40], cur_text[40];
/* Gaussian-smoothed frequency pulse over 3 symbols; it is symmetric, so only
 * the first half is kept, scaled to 0..32767 (3.75 KB for FT8 instead of
 * 15 KB). Sized for FT8, the longer symbol. */
#define HALF_MAX (3u * 1280u / 2u)
static int16_t *pulse;
static uint32_t tx_ready;
static volatile uint32_t tx_active, tx_mark, tx_n, tx_begin, tx_stop;
static volatile uint32_t pend_valid, pend_parity;
static volatile uint32_t last_mark, last_parity, have_mark;
static float phase;

/* The voice TX files' own rate, 16-bit samples (the IC-9700's is 16000). Not FS, the rate of the sound we
 * make (audio.tx: 8 kHz on every radio). */
#define VOICE_RATE ic_voice_tx_wav_rate()
#define NEED_BYTES (14u * VOICE_RATE * 2u)         /* 14 s of one channel */
#define MAKE_BYTES (29u * VOICE_RATE)              /* 14.5 s of one channel, which is what we write */

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static char vpath[] = "C:\\IC-705\\VoiceTx\\voicetx0.wav";
static const char BAK[] = "C:\\IC-705\\FT8VTX.BAK";    /* the user's recording while FT8 runs */
static const char INF[] = "C:\\IC-705\\FT8VTX.INF";    /* "<channel>B": BAK holds it, "<channel>N": the memory was empty */
static uint32_t voice_ready;
static volatile uint32_t held;               /* [STOP TX] pressed, the worker has not taken it yet */
static volatile int tx_handle;               /* the SDK's request (ic_tx_request) */
static volatile uint32_t ending;             /* ic_tx_end asked for this transmission */
/* a station heard near our audio frequency in the last slot of each parity:
 * it would be on the air in our next slot of that parity, so we do not send over it */
static volatile uint8_t near_busy[2];
#define TX_MAX_MS 16000u                     /* FT8: 0.5 s + 12.64 s + up to 1.5 s late (FT4 less) */

static void set_channel(char *path, int ch) { path[sizeof vpath - 6] = (char)('0' + ch); }

/* bytes of audio data of one channel of a voice TX file, -1 = no file, -2 = it could not be
 * opened for another reason (it may be there: never treat it as missing) */
#define NO_FILE (-5)        /* the firmware's "no such file" (seen in the emulator, 2026-12-14) */

static int32_t wav_data(const char *path)
{
    uint8_t h[44];
    int f = ic_file_open(path, 0);
    if (f < 0) {
        ic_log_u32("ft8.voice_open", (uint32_t)f);  /* the error code (FT8EVT.TXT) */
        return f == NO_FILE ? -1 : -2;
    }
    int n = ic_file_read(f, h, sizeof h);
    ic_file_close(f);
    if (n != (int)sizeof h)
        return 0;
    const uint32_t n40 = (uint32_t)h[40] | (uint32_t)h[41] << 8 | (uint32_t)h[42] << 16 | (uint32_t)h[43] << 24;
    return (int32_t)(h[22] == 2u ? n40 / 2u : n40);     /* two channels: the IC-9700 takes them too */
}

#define BUF_BYTES 2048u
static uint8_t *buf;                        /* file copies, from the heap (ft8_tx_prepare) */

static int copy_file(const char *src, const char *dst)
{
    if (!buf)
        return 0;
    ic_file_delete(dst);
    int in = ic_file_open(src, 0);
    if (in < 0) {
        ic_log_u32("ft8.copy_open", (uint32_t)in);
        return 0;
    }
    int out = ic_file_open(dst, 1);
    if (out < 0) {
        ic_log_u32("ft8.copy_create", (uint32_t)out);
        ic_file_close(in);
        return 0;
    }
    int ok = 1, n;
    while (ok && (n = ic_file_read(in, buf, BUF_BYTES)) > 0)
        ok = ic_file_write(out, buf, (uint32_t)n) == n;
    ic_file_close(in);
    return (ic_file_close(out) == 0) && ok && n == 0;
}

static int write_small(const char *path, const char *text, uint32_t n)
{
    ic_file_delete(path);
    int f = ic_file_open(path, 1);
    if (f < 0) {
        ic_log_u32("ft8.small_create", (uint32_t)f);
        return 0;
    }
    int ok = ic_file_write(f, text, n) == (int)n;
    return (ic_file_close(f) == 0) && ok;
}

static int write_silence(const char *path)
{
    static const uint8_t head[44] = {
        'R','I','F','F', 0,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0, 1,0, 1,0,
        0,0,0,0, 0,0,0,0, 2,0, 16,0, 'd','a','t','a', 0,0,0,0 };
    uint8_t h[44];
    if (!buf)
        return 0;
    for (int i = 0; i < 44; i++)
        h[i] = head[i];
    put32(h + 4, 36u + MAKE_BYTES);
    put32(h + 24, VOICE_RATE);
    put32(h + 28, VOICE_RATE * 2u);
    put32(h + 40, MAKE_BYTES);
    int f = ic_file_open(path, 1);
    if (f < 0)
        return 0;
    int ok = ic_file_write(f, h, sizeof h) == (int)sizeof h;
    for (uint32_t i = 0; i < BUF_BYTES; i++)
        buf[i] = 0;
    for (uint32_t left = MAKE_BYTES; ok && left; ) {
        uint32_t n = left < BUF_BYTES ? left : BUF_BYTES;
        ok = ic_file_write(f, buf, n) == (int)n;
        left -= n;
    }
    return (ic_file_close(f) == 0) && ok;
}

/* let the firmware check the voice TX files again, as after a card change,
 * and wait (at most 5 s) until memory `ch` shows `want` (0 = recorded,
 * 1 = empty). The check runs in a firmware task some time after the request:
 * right after it the memory still shows its old state, so waiting only while
 * it shows 3 (checking) can end before the check has begun (seen in the
 * emulator: the new silent file was not taken about half of the time). */
static void rescan(int ch, int want)
{
    for (int tries = 0; tries < 100 && !ic_voice_tx_rescan(); tries++)
        ic_sleep_ms(50);
    for (int tries = 0; tries < 100 && ic_voice_tx_memory((uint32_t)ch - 1u) != want; tries++)
        ic_sleep_ms(50);
}

/* put the user's voice memory back as it was before FT8 started (also after a
 * power cut while FT8 ran: the marker file is still there) */
static void restore(void)
{
    char inf[2] = { 0, 0 };
    int f = ic_file_open(INF, 0);
    if (f < 0) {
        ic_log_u32("ft8.voice_inf_open", (uint32_t)f);  /* also when there is none (no marker: normal) */
        return;
    }
    int n = ic_file_read(f, inf, 2);
    ic_file_close(f);
    int ch = inf[0] - '0';
    if (n == 2 && ch >= 1 && ch <= 8) {
        char path[sizeof vpath];
        for (uint32_t i = 0; i < sizeof vpath; i++)
            path[i] = vpath[i];
        set_channel(path, ch);
        ic_file_delete(path);
        int ok = inf[1] == 'B' ? copy_file(BAK, path) : 1;
        ic_log_u32("ft8.voice_restored", (uint32_t)ok);
        if (!ok)
            return;                               /* keep the backup and the marker */
        if (inf[1] == 'B')
            ic_file_delete(BAK);
        rescan(ch, inf[1] == 'B' ? 0 : 1);          /* the recording back, or empty again */
    }
    ic_file_delete(INF);
}

/* FT8 starts: a voice memory of at least 14 s is used as it is (only its
 * sound is replaced while sending); a shorter recording is put aside and an
 * empty memory filled, both with 14.5 s of silence, until FT8 stops.
 * 1: usable, 0: not */
static int ensure_voice_file(void)
{
    restore();
    if (!VOICE_RATE) {
        ic_log("ft8.no_voice_files");           /* a radio without voice memories */
        return 0;
    }
    set_channel(vpath, IC_CFG_TX_CHANNEL);
    int32_t data = wav_data(vpath);
    ic_log_u32("ft8.voice_file_bytes", (uint32_t)data);
    if (data < -1) {            /* not "missing": the user's recording may be there, leave it alone */
        ic_log("ft8.voice_open_failed");
        return 0;
    }
    if (data >= (int32_t)NEED_BYTES) {
        if (ic_voice_tx_memory(IC_CFG_TX_CHANNEL - 1u) != 0)
            rescan(IC_CFG_TX_CHANNEL, 0);
        return ic_voice_tx_memory(IC_CFG_TX_CHANNEL - 1u) == 0;
    }
    char inf[2] = { (char)('0' + IC_CFG_TX_CHANNEL), data >= 0 ? 'B' : 'N' };
    if (data >= 0 && !copy_file(vpath, BAK)) {         /* the user's recording first */
        ic_log("ft8.voice_backup_failed");
        return 0;
    }
    if (!write_small(INF, inf, 2)) {
        ic_log("ft8.voice_marker_failed");
        return 0;
    }
    ic_file_delete(vpath);
    if (data >= 0)
        rescan(IC_CFG_TX_CHANNEL, 1);                  /* seen empty first (as libs/afsk): else the user's "recorded" is
                                                        * taken for ours, and we are "ready" while the radio still reads */
    int ok = write_silence(vpath);
    ic_log_u32("ft8.voice_file_created", (uint32_t)ok);
    if (!ok)
        return 0;
    rescan(IC_CFG_TX_CHANNEL, 0);
    ic_log_u32("ft8.voice_memory", (uint32_t)ic_voice_tx_memory(IC_CFG_TX_CHANNEL - 1u));
    return ic_voice_tx_memory(IC_CFG_TX_CHANNEL - 1u) == 0;
}

/* worker thread, once: the pulse table, and the voice memory left by a
 * session that was cut off */
void ft8_tx_prepare(void)
{
    if (!IC_CFG_TX_TEST && !IC_CFG_QSO)
        return;
    buf = ic_alloc(BUF_BYTES);
    restore();
    pulse = (int16_t *)ic_alloc(HALF_MAX * sizeof(int16_t));
    if (!pulse || !buf) {
        ic_log("ft8.tx_no_memory");
        return;
    }
    tx_ready = 1;
    ic_log("ft8.tx_ready");
}

/* worker thread: FT8 was started (1) or stopped (0) from the mode list */
void ft8_tx_launch(int on)
{
    if (!tx_ready)
        return;
    if (on) {
        voice_ready = (uint32_t)ensure_voice_file();
        ic_log_u32("ft8.voice_ready", voice_ready);
    } else {
        pend_valid = 0;
        if (tx_active) {
            ic_tx_end(tx_handle);
            tx_active = 0;
        }
        voice_ready = 0;
        restore();
    }
}

/* worker thread, while nothing is sent or queued: the symbol shape of a mode */
void ft8_tx_set_mode(int is_ft4)
{
    ft4 = is_ft4 ? 1u : 0u;
    NSPS = ft4 ? 384u : 1280u;
    NN = ft4 ? FT4_NN : FT8_NN;
    NWAVE = NN * NSPS;
    HALF = 3u * NSPS / 2u;
    LATE = ft4 ? FS : FS * 3u / 2u;              /* FT4: 5.04 s of 7.5 s, start at most 1 s late */
    tone_hz = (float)FS / (float)NSPS;
    pend_valid = 0;
    if (!pulse)
        return;
    const float k = 5.336446f, bt = ft4 ? 1.0f : 2.0f;   /* k = pi * sqrt(2 / ln 2) */
    for (uint32_t i = 0; i < HALF; i++) {
        float t = (float)i / NSPS - 1.5f;
        pulse[i] = (int16_t)((erff(k * bt * (t + 0.5f)) - erff(k * bt * (t - 0.5f))) * 0.5f * 32767.0f + 0.5f);
    }
}

/* worker thread: send `text` in the next slot of `parity` (0 = second 0/30,
 * 1 = second 15/45). 1 = queued. */
int ft8_tx_queue(const char *text, uint32_t parity)
{
    if (!tx_ready || !voice_ready || held)
        return 0;
    ftx_message_t msg;
    ftx_message_init(&msg);
    if (ftx_message_encode(&msg, (ftx_callsign_hash_interface_t *)ft8_hash_if(), text) != FTX_MESSAGE_RC_OK) {
        ic_log("ft8.tx_encode_failed");
        ic_log(text);
        return 0;
    }
    pend_valid = 0;
    if (ft4)
        ft4_encode(msg.payload, pend_tones);
    else
        ft8_encode(msg.payload, pend_tones);
    strncpy(pend_text, text, sizeof pend_text - 1);
    pend_text[sizeof pend_text - 1] = 0;
    pend_parity = parity;
    pend_valid = 1;
    return 1;
}

void ft8_tx_unqueue(void)
{
    pend_valid = 0;
}

static float tx_hz = 1500.0f;               /* the lowest tone of this transmission */

static int tone_at(int s)
{
    return tones[s < 0 ? 0 : s >= (int)NN ? (int)NN - 1 : s];
}

static int16_t next_sample(void)
{
    if (tx_n >= NWAVE)
        return 0;
    const float two_pi = 6.2831853f;
    uint32_t n = tx_n++;
    int s = (int)(n / NSPS);
    float dev = 0;
    for (int k = s - 1; k <= s + 1; k++) {
        int i = (int)n - k * (int)NSPS + (int)NSPS;
        if (i >= 0 && i < 3 * (int)NSPS)
            dev += tone_at(k) * (float)pulse[i < (int)HALF ? i : 3 * (int)NSPS - 1 - i] * (1.0f / 32767.0f);
    }
    phase += two_pi * (tx_hz + dev * tone_hz) / FS;
    if (phase > two_pi)
        phase -= two_pi;
    float a = 0.5f;
    const uint32_t ramp = NSPS / 8u;
    if (n < ramp)
        a *= 0.5f * (1.0f - cosf(3.1415927f * n / ramp));
    else if (n >= NWAVE - ramp)
        a *= 0.5f * (1.0f - cosf(3.1415927f * (NWAVE - n) / ramp));
    return (int16_t)(a * 32767.0f * sinf(phase));
}

/* audio.tx: only while our own transmission runs */
void on_tx(int16_t *s)
{
    if (!tx_active)
        return;
    for (int i = 0; i < IC_AUDIO_TX_BLOCK; i++)
        s[i] = (ft8_rx_samples() - tx_mark < tx_begin) ? 0 : next_sample();
}

/* Where a transmission started now would go out: not known, or in another band than the one we hear
 * (a satellite mode, a split or duplex across bands): then nothing is sent. A split inside the band is the
 * user's. This says nothing about where the radio may transmit: its own judgement alone decides that. */
static uint32_t tx_dial;                    /* the dial frequency the last transmission went out on */
static int tx_elsewhere(void)
{
    const uint32_t t = ic_tx_frequency_hz();
    if (!t || ic_band(t) != ic_band(ic_frequency_hz()))
        return 1;
    tx_dial = t;
    return 0;
}

uint32_t ft8_tx_dial(void)
{
    return tx_dial;
}

/* Why the last transmission asked for was not sent, or was cut off: for the panel. 0: it was sent */
#define WHY_UNKNOWN 1
#define WHY_OTHER_BAND 2
static volatile int tx_why;
static void set_why(int why)
{
    if (why == tx_why)
        return;
    tx_why = why;
    ft8_ui_dirty();
}

/* The radio may not transmit now (the IC-9700's DD mode, a frequency it does not send on): what is queued is asked
 * for again in every slot of ours, and the panel shows why it is not sent in place of "NEXT:" */
int ft8_tx_inhibited(void)
{
    return !tx_active && tx_why == IC_TX_E_INHIBIT;
}

const char *ft8_tx_why(void)                 /* at most 240 dots wide (ic_text cuts the rest); "" none */
{
    switch (tx_why) {
    case 0:               return "";
    case WHY_UNKNOWN:     return "NOT SENT: FREQ UNKNOWN";
    case WHY_OTHER_BAND:  return "NOT SENT: OTHER BAND";
    case IC_TX_E_INHIBIT: return ic_ui_two_bands() ? "NOT SENT: DUALWATCH/SAT" : "NOT SENT: TX INHIBITED";
    case IC_TX_E_BUSY:    return "NOT SENT: CHANNEL BUSY";
    case IC_TX_E_OTHER:   return "NOT SENT: RADIO SENDING";
    default:              return "NOT SENT";
    }
}

static void begin(uint32_t mark, uint32_t late)
{
    if (tx_elsewhere()) {
        const uint32_t t = ic_tx_frequency_hz();
        ic_log_u32("ft8.tx_elsewhere", t);
        ft8_tx_cancel();                     /* the QSO too: it would only ask again */
        set_why(t ? WHY_OTHER_BAND : WHY_UNKNOWN);
        return;
    }
    memcpy(tones, pend_tones, sizeof tones);
    strcpy(cur_text, pend_text);
    pend_valid = 0;
    tx_mark = mark;
    tx_begin = late > START ? late : START;
    tx_stop = tx_begin + NWAVE + FS / 10u;
    tx_n = 0;
    phase = 0;
    tx_hz = (float)ft8_cfg.tx_hz;               /* a change on the settings page: from the next transmission */
    /* the SDK keys at its next ui.tick (a few ms), after its checks; a station near our frequency
     * in this parity's last slot makes it give up within 1 s (IC_TX_E_BUSY): this slot is not sent */
    ic_tx_channel_busy(near_busy[pend_parity & 1u]);
    struct ic_tx_req r = { IC_TX_VOICE, (uint8_t)(IC_CFG_TX_CHANNEL - 1u), 0, TX_MAX_MS, 1000u, 0 };
    int h = ic_tx_request(&r);
    if (h <= 0) {
        ic_log_u32("ft8.tx_refused", (uint32_t)h);
        if (h == IC_TX_E_INHIBIT && ic_ui_two_bands())
            ft8_tx_cancel();                 /* refused for as long as both bands are shown */
        set_why(h);
        return;
    }
    set_why(0);
    tx_handle = h;
    ending = 0;
    tx_active = 1;
    ic_log_u32("ft8.tx_start_ms", late / 8u);
    ic_log(cur_text);
    ft8_qso_sent();
}

/* the worker, for every decoded slot (ft8.c): is a station near our audio frequency? */
void ft8_tx_heard(const struct ft8_slot *s)
{
    uint32_t near = 0, span = s->ft4 ? 90u : 55u;
    for (uint32_t i = 0; i < s->n; i++) {
        int32_t d = (int32_t)s->d[i].hz - ft8_cfg.tx_hz;
        if (d < (int32_t)span && d > -(int32_t)span)
            near = 1;
    }
    near_busy[s->parity & 1u] = (uint8_t)near;
    if (near)
        ic_log_u32("ft8.tx_near", s->parity);
}

/* from ui.tick: a slot of `parity` starts at RX sample `mark` */
void ft8_tx_slot(uint32_t parity, uint32_t mark)
{
    last_mark = mark;
    last_parity = parity;
    have_mark = 1;
    if (tx_ready && voice_ready && !tx_active && pend_valid && pend_parity == last_parity)
        begin(mark, 0);
}

/* from ui.tick */
void ft8_tx_tick(void)
{
    uint32_t now = ft8_rx_samples();
    if (tx_active && !ending && now - tx_mark >= tx_stop) {
        ic_tx_end(tx_handle);                    /* the signal has ended */
        ending = 1;
    }
    if (tx_active) {
        int st = ic_tx_state_of(tx_handle);
        if (st != IC_TX_WAITING && st != IC_TX_ON) {   /* ended: its end, the SDK's limit, refused, ... */
            tx_active = 0;
            ic_log_u32("ft8.tx_end", tx_n);
            if (st != IC_TX_DONE)
                ic_log_u32("ft8.tx_state", (uint32_t)st);
            if (st < 0)
                set_why(st);
        }
    }
    /* queued just after the boundary: start late, up to 1.5 s */
    if (tx_ready && voice_ready && !tx_active && pend_valid && have_mark && pend_parity == last_parity
        && now - last_mark < LATE)
        begin(last_mark, now - last_mark);
}

int ft8_tx_active(void)
{
    return (int)tx_active;
}

/* on the air: not while the SDK waits for the channel (it may give up: then nothing is sent) */
int ft8_tx_on_air(void)
{
    return tx_active && ic_tx_state_of(tx_handle) == IC_TX_ON;
}

int ft8_tx_enabled(void)
{
    return (int)(tx_ready && voice_ready);
}

const char *ft8_tx_text(void)
{
    return tx_active ? cur_text : (pend_valid ? pend_text : "");
}

/* [STOP TX] (the UI): stop what is being sent now, drop what is queued and
 * stop the QSO. Only this press: [CQ] or answering a station sends again
 * (the owner, 2026-12-13: before, sending stayed off until the next
 * power-on). Until the worker has taken the QSO's stop (ft8_qso_poll ->
 * ft8_tx_release) nothing new is queued, so a slot decided just before the
 * press cannot start. A tx_test-only build (no QSO) would queue its test
 * line again in the next slot, so there it stays off as before. */
void ft8_tx_cancel(void)
{
    held = 1;
    pend_valid = 0;
    if (tx_active) {
        ic_tx_end(tx_handle);
        tx_active = 0;
    }
    if (!IC_CFG_QSO)
        tx_ready = 0;
    ft8_qso_stop();
    set_why(0);
    ic_log("ft8.tx_cancelled");
}

/* the worker, after the QSO's stop was taken: queueing allowed again */
void ft8_tx_release(void)
{
    held = 0;
    pend_valid = 0;
}
