/* SPDX-License-Identifier: MIT */
/* APRS IGATE: the thread that holds the connection to APRS-IS (aprs_net.h), and the two
 * queues between it and the decoder's thread.
 *   G2: the login (passcode from the settings, else -1: receive only), the lines it gets.
 *   G3: packets heard on the radio go to APRS-IS through aprs_gate.c's rules, only while the
 *       owner's [IGATE] is on and the server has verified the passcode (rf -> net queue).
 *   G4: station lines from APRS-IS go to the decoder's thread (net -> rf queue), which puts
 *       them into the stations as "from the network" (aprs.c). They never go to the IGate:
 *       net_heard is called only for frames decoded from the radio's audio. Our own position
 *       to APRS-IS every 30 min (setting pos_report, off by default).
 * Nothing here can key the radio: the module has no transmitter part (aprs_nosend.c). */
#include <stdint.h>
#include "ic705.h"
#include "../../aprs/src/aprs_net.h"
#include "../../aprs/src/aprs_ax25.h"
#include "../../aprs/src/aprs_tab.h"
#include "../../aprsplus/src/aprs_is.h"
#include "../../aprsplus/src/aprs_gate.h"

#define OPEN_MS 8000u
#define SEND_MS 3000u
#define LAST_MAX 54u
#define POS_EVERY_MS (30u * 60u * 1000u)
#define POS_FIRST_MS 10000u                 /* the first report this long after the login */
#define RF_Q 4u                             /* lines heard on the radio, waiting for the network thread */
#define RF_LINE 512u
#define NET_Q 8u                            /* lines from APRS-IS, waiting for the decoder's thread */
#define NET_LINE 256u

extern volatile uint32_t aprs_on;

volatile uint32_t aprs_net_on, aprs_net_igate, aprs_net_link, aprs_net_sum;
volatile uint32_t aprs_net_lines, aprs_net_state, aprs_net_connects;   /* the tests */
volatile int32_t aprs_net_err;
volatile uint32_t aprs_net_gated, aprs_net_not, aprs_net_drop, aprs_net_pos_sent, aprs_net_heard, aprs_net_bad;
static struct net_view pub;
static char server[41], call[10], pass[8], last[LAST_MAX + 1u];
static uint32_t port, range, pos_on, gate_set;

/* the big parts, from the heap (ic_alloc, at the network thread's start): the module's own
 * area is nearly full. rf -> net: written by the decoder's thread, read by the network thread;
 * net -> rf: the other way. */
struct net_mem {
    struct aprs_is is;
    struct aprs_gate gate;
    char rf_q[RF_Q][RF_LINE];
    uint16_t rf_n[RF_Q];
    char net_q[NET_Q][NET_LINE];
    uint16_t net_n[NET_Q];
    char line[NET_LINE];
    char out[RF_LINE];
    char rxbuf[256];
};
static struct net_mem *mem;
static volatile uint32_t rf_head, rf_tail, net_head, net_tail;
#define is (mem->is)
#define gate (mem->gate)
#define rf_q (mem->rf_q)
#define rf_n (mem->rf_n)
#define net_q (mem->net_q)
#define net_n (mem->net_n)
#define rxbuf (mem->rxbuf)

void net_view(struct net_view *v)
{
    const char *a = (const char *)&pub;
    char *b = (char *)v;
    for (uint32_t i = 0; i < sizeof pub; i++)
        b[i] = a[i];
    v->server = server;
    v->call = call;
    v->last = last;
}

/* ---- the decoder's thread ---- */
void net_heard(const struct aprs_ax25 *x)
{
    if (!mem || !aprs_net_igate || is.state != IS_VERIFIED)
        return;
    const uint32_t h = rf_head;
    if (h - rf_tail >= RF_Q) {
        aprs_net_drop++;
        return;
    }
    const uint32_t n = aprs_gate_line(&gate, x, aprs_net_clock() / 9600u, rf_q[h % RF_Q], RF_LINE);
    if (!n) {
        aprs_net_not++;
        return;
    }
    rf_n[h % RF_Q] = (uint16_t)n;
    rf_head = h + 1u;
}

/* "CALL", "CALL-15", "CALL*": 1..6 letters or digits, SSID 0..15; 1 = read */
static uint32_t read_addr(const char *s, uint32_t n, struct aprs_addr *a, uint32_t *star)
{
    uint32_t i = 0, k = 0;
    *star = n && s[n - 1u] == '*';
    if (*star)
        n--;
    while (i < n && s[i] != '-') {
        char c = s[i++];
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 32);
        if (k >= 6u || !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')))
            return 0;
        a->call[k++] = c;
    }
    if (!k)
        return 0;
    a->call[k] = 0;
    a->ssid = 0;
    a->h = 0;
    if (i < n) {
        uint32_t v = 0, d = 0;
        for (i++; i < n; i++, d++) {
            if (s[i] < '0' || s[i] > '9' || d >= 2u)
                return 0;
            v = v * 10u + (uint32_t)(s[i] - '0');
        }
        if (!d || v > 15u)
            return 0;
        a->ssid = (uint8_t)v;
    }
    return 1;
}

uint32_t net_take(struct aprs_ax25 *x)
{
    if (!mem)
        return 0;
    char *const line = mem->line;
    for (;;) {
        const uint32_t t = net_tail;
        if (t == net_head)
            return 0;
        const uint32_t n = net_n[t % NET_Q];
        for (uint32_t i = 0; i < n; i++)
            line[i] = net_q[t % NET_Q][i];
        net_tail = t + 1u;
        /* "SRC>DEST,PATH,...:info" */
        uint32_t colon = 0, gt = 0;
        while (colon < n && line[colon] != ':')
            colon++;
        while (gt < colon && line[gt] != '>')
            gt++;
        uint32_t star;
        if (colon >= n || gt == 0 || gt >= colon || !read_addr(line, gt, &x->a[1], &star)) {
            aprs_net_bad++;
            continue;
        }
        uint32_t a = gt + 1u, e = a;
        while (e < colon && line[e] != ',')
            e++;
        if (!read_addr(line + a, e - a, &x->a[0], &star)) {
            aprs_net_bad++;
            continue;
        }
        x->naddr = 2;
        uint32_t last_star = 0;
        for (a = e + 1u; a < colon && e < colon; a = e + 1u) {
            e = a;
            while (e < colon && line[e] != ',')
                e++;
            /* path words that are no AX.25 address (q constructs with lower case are) are left out */
            if (x->naddr < APRS_MAX_ADDR && read_addr(line + a, e - a, &x->a[x->naddr], &star)) {
                if (star)
                    last_star = x->naddr;
                x->naddr++;
            }
        }
        for (uint32_t i = 2; i <= last_star && i < x->naddr; i++)
            x->a[i].h = 1;
        uint32_t k = 0;
        for (; x->a[0].call[k]; k++)
            x->dest6[k] = x->a[0].call[k];
        for (; k < 6u; k++)
            x->dest6[k] = ' ';
        x->dest6[6] = 0;
        x->info = (const uint8_t *)line + colon + 1u;
        x->info_len = (uint16_t)(n - colon - 1u);
        aprs_net_heard++;
        return 1;
    }
}

/* ---- the network thread ---- */
static void on_line(void *ctx, const char *l, uint32_t n)
{
    (void)ctx;
    uint32_t i = 0;
    for (; i < n && i < LAST_MAX; i++)
        last[i] = l[i] >= 0x20 && l[i] < 0x7F ? l[i] : '.';
    last[i] = 0;
    const uint32_t h = net_head;
    if (n >= NET_LINE || h - net_tail >= NET_Q)
        return;                               /* too long, or the decoder is behind: not shown */
    for (i = 0; i < n; i++)
        net_q[h % NET_Q][i] = l[i];
    net_n[h % NET_Q] = (uint16_t)n;
    net_head = h + 1u;
}

static void copy_setting(char *o, uint32_t size, const char *s, int upper)
{
    uint32_t i = 0;
    while (s && s[i] && s[i] != ' ' && i + 1u < size) {
        const char c = s[i];
        o[i++] = upper && c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
    }
    o[i] = 0;
}

/* "192.168.50.10" -> the address; 0 = a name */
static uint32_t parse_ip(const char *s)
{
    uint32_t ip = 0, part = 0, digits = 0, dots = 0;
    for (;; s++) {
        if (*s >= '0' && *s <= '9') {
            part = part * 10u + (uint32_t)(*s - '0');
            if (++digits > 3u || part > 255u)
                return 0;
        } else if (*s == '.' || !*s) {
            if (!digits)
                return 0;
            ip = ip << 8 | part;
            part = digits = 0;
            if (!*s)
                break;
            if (++dots > 3u)
                return 0;
        } else {
            return 0;
        }
    }
    return dots == 3u ? ip : 0;
}

/* ms from the receive audio's samples (9.6 kHz): wraps as the count does */
static uint32_t now_ms(void)
{
    static uint32_t prev, rem, ms;
    const uint32_t w = aprs_net_clock();
    rem += (w - prev) * 5u;
    prev = w;
    ms += rem / 48u;
    rem %= 48u;
    return ms;
}

/* "JJ1BBY-1>APRS,TCPIP*:!3541.11NI13946.03E&IC-705 RX-only IGate" (symbol: IGate, I over &) */
static uint32_t pos_line(char *o, int32_t lat, int32_t lon)
{
    static const char mid[] = ">APRS,TCPIP*:!", tail[] = "&IC-705 RX-only IGate";
    char la[9], lo[10];
    uint32_t k = 0;
    tab_lat_text(lat, la);
    tab_lon_text(lon, lo);
    for (const char *p = call; *p; p++)
        o[k++] = *p;
    for (const char *p = mid; *p; p++)
        o[k++] = *p;
    for (uint32_t i = 0; i < 8u; i++)
        o[k++] = la[i];
    o[k++] = 'I';
    for (uint32_t i = 0; i < 9u; i++)
        o[k++] = lo[i];
    for (const char *p = tail; *p; p++)
        o[k++] = *p;
    o[k] = 0;
    return k;
}

static void publish(int32_t wlan, int32_t err, uint32_t ip, uint32_t now, uint32_t pos_ok)
{
    const uint32_t retry = is.state == IS_IDLE && (int32_t)(is.t_retry - now) > 0 ? (is.t_retry - now + 999u) / 1000u : 0u;
    pub.wlan = wlan;
    pub.is_state = is.state;
    pub.why = is.why;
    pub.err = err;
    pub.lines = is.lines;
    pub.connects = is.connects;
    pub.retry_s = retry;
    pub.port = port;
    pub.ip = ip;
    pub.pass_set = pass[0] != 0;
    pub.gate_ok = gate_set;
    pub.gated = is.sent - aprs_net_pos_sent;
    pub.not_gated = aprs_net_not;
    pub.gate_drop = aprs_net_drop;
    pub.pos_on = pos_on;
    pub.pos_sent = aprs_net_pos_sent;
    pub.pos_ok = pos_ok;
    pub.net_heard = aprs_net_heard;
    aprs_net_lines = is.lines;
    aprs_net_state = is.state;
    aprs_net_connects = is.connects;
    aprs_net_err = err;
    aprs_net_gated = pub.gated;
    aprs_net_link = is.state >= IS_VERIFIED ? 2u : is.state != IS_OFF ? 1u : 0u;
    aprs_net_sum = (uint32_t)wlan ^ is.state << 3 ^ is.why << 6 ^ is.lines << 9 ^ is.connects << 22 ^ retry << 12
                   ^ (uint32_t)err << 1 ^ aprs_net_on << 31 ^ aprs_net_igate << 30 ^ pub.gated << 16 ^ aprs_net_not << 20
                   ^ aprs_net_pos_sent << 26 ^ pos_ok << 29 ^ aprs_net_heard << 5;
}

void net_worker(void *arg)
{
    (void)arg;
    int h = -1;
    int32_t err = 0;
    uint32_t ip = 0, t_pos = 0, pos_due = 0, was_verified = 0;
    copy_setting(server, sizeof server, ic_setting_str("server"), 0);
    copy_setting(call, sizeof call, ic_setting_str("mycall"), 1);
    copy_setting(pass, sizeof pass, ic_setting_str("passcode"), 0);
    port = (uint32_t)ic_setting_int("port");
    range = (uint32_t)ic_setting_int("range_km");
    pos_on = (uint32_t)ic_setting_int("pos_report");
    gate_set = (uint32_t)ic_setting_int("igate");
    struct net_mem *m = (struct net_mem *)ic_alloc(sizeof(struct net_mem));
    if (!m) {
        ic_log("aprs.net_no_memory");
        return;
    }
    char *const out = m->out;
    mem = m;
    aprs_is_init(&is, call, pass, range, on_line, 0);     /* the passcode is never logged or shown */
    aprs_gate_init(&gate, call);
    ic_log("aprs.net_ready");
    while (!ic_module_stopping()) {
        uint32_t now = now_ms();
        const int32_t wlan = ic_net_state();
        const uint32_t on = aprs_net_on && aprs_on && call[0] && server[0];
        int32_t la = 0, lo = 0;
        const uint32_t pos_ok = aprs_net_own(&la, &lo);
        if (pos_ok)
            aprs_is_position(&is, la, lo);
        if (!on || !gate_set)
            aprs_net_igate = 0;
        const uint32_t act = aprs_is_tick(&is, now, on, wlan == IC_NET_STATION_UP);
        if (act == IS_DO_CLOSE && h >= 0) {
            ic_tcp_close(h);
            h = -1;
        }
        if (act == IS_DO_CONNECT) {
            publish(wlan, err, ip, now, pos_ok);
            int r = 0;
            ip = parse_ip(server);
            if (!ip)
                r = ic_net_resolve(server, &ip);
            if (r == 0)
                r = ip ? ic_tcp_open(ip, (uint16_t)port, OPEN_MS) : IC_NET_E_ARG;
            now = now_ms();
            if (r >= 0) {
                h = r;
                err = 0;
                aprs_is_connected(&is, now);
            } else {
                err = r;
                aprs_is_failed(&is, now);
            }
            ic_log_u32("aprs.net_connect", (uint32_t)r);
        }
        /* verified: our position soon after the login, then every 30 min */
        const uint32_t verified = is.state == IS_VERIFIED;
        if (verified && !was_verified) {
            t_pos = now;
            pos_due = POS_FIRST_MS;
        }
        was_verified = verified;
        if (verified && pos_on && pos_ok && now - t_pos >= pos_due) {
            const uint32_t n = pos_line(out, la, lo);
            if (aprs_is_send(&is, out, n)) {
                aprs_net_pos_sent++;
                ic_log("aprs.net_position");
            }
            t_pos = now;
            pos_due = POS_EVERY_MS;
        }
        /* packets heard on the radio: to APRS-IS (aprs_is_send refuses unless verified) */
        while (rf_tail != rf_head) {
            const uint32_t t = rf_tail;
            if (aprs_is_send(&is, rf_q[t % RF_Q], rf_n[t % RF_Q]))
                ic_log("aprs.net_gated");
            rf_tail = t + 1u;
        }
        if (h >= 0) {
            int r = 0;
            for (uint32_t k = 0; k < 8u; k++) {
                r = ic_tcp_recv(h, rxbuf, sizeof rxbuf);
                if (r <= 0)
                    break;
                aprs_is_feed(&is, rxbuf, (uint32_t)r, now);
            }
            while (r >= 0) {
                const uint32_t n = aprs_is_take(&is, rxbuf, sizeof rxbuf);
                if (!n)
                    break;
                r = ic_tcp_send(h, rxbuf, n, SEND_MS);
                if (r >= 0 && r != (int)n)
                    r = IC_NET_E_TIMEOUT;
            }
            if (r < 0) {
                err = r;
                ic_tcp_close(h);
                h = -1;
                aprs_is_closed(&is, now);
                ic_log_u32("aprs.net_closed", (uint32_t)r);
            }
        }
        publish(wlan, err, ip, now, pos_ok);
        ic_sleep_ms(50);
    }
    if (h >= 0)
        ic_tcp_close(h);
}
