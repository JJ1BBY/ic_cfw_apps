/* The network API for modules (MIT, see sdk/LICENSE): TCP through the
 * radio's own WLAN part, over the firmware's driver, or
 * through its wired LAN, over the firmware's TCP/IP library (IC_NET_LAN:
 * profile [net] kind = "lan", the IC-9700).
 *
 * The driver functions are TI SimpleLink's form as read from the code
 * (the profile's [net]). Sockets are always non-blocking, as the firmware's
 * own TCP use makes them (0x20230040): connect and send are retried every
 * 10 ms while the driver says "not yet", so a module's thread waits in
 * ic_sleep_ms, where a module being taken out can be ended. Every call runs
 * only on a thread the module started (never in a hook or ui.tick). */
#include <stdint.h>
#include "ic705.h"

/* the driver's answers (TI's BSD error numbers, negative) */
#define SL_EAGAIN    (-11)     /* no data yet (non-blocking recv) [guess: TI's value; the radio not yet checked] */
#define SL_EISCONN   (-106)    /* connect again on a connected socket [guess: TI's value] */
#define SL_EALREADY  (-114)    /* connect / send still going (the firmware retries on this) */

#define NET_SOCKETS 2
#define NET_STEP_MS 10

/* for the tests: open sockets of the module (bit i = handle i), and how many
 * times a module was taken out with one still open */
volatile uint32_t ic__net_slots, ic__net_left;

#if defined(IC_NET_SOCKET) && defined(IC_RTOS_THREAD_CREATE)

int ic__in_module_thread(void);

struct sl_sockaddr_in {
    uint16_t family;            /* 2 = IPv4; the wired LAN's library: the size, 16, then 2 */
    uint16_t port;              /* network order */
    uint32_t addr;              /* network order */
    uint8_t zero[8];
};

static int16_t sock_sd[NET_SOCKETS] = { -1, -1 };
static volatile uint8_t sock_opening[NET_SOCKETS];

static uint32_t swap32(uint32_t v)
{
    return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
}

#ifdef IC_NET_LAN
/* The wired LAN. The library's calls answer -1 and keep the reason for each socket (positive numbers, its
 * own table of texts); here they are given on as the WLAN driver's are: the reason, negative. The library's
 * numbers [V instructions, and run in the emulator]: */
#define LAN_WOULD_BLOCK 235
#define LAN_IN_PROGRESS 236
#define LAN_ALREADY     237
#define LAN_NO_BUFFER   255    /* no memory for a packet just now */
#define LAN_IS_CONN     256
#define LAN_DONT_WAIT   0x80   /* send and recv: this call does not wait */

static int lan_answer(int sd, int r)
{
    if (r >= 0)
        return r;
    int e = ((int (*)(int))IC_NET_LAST_ERROR)(sd);
    return e == LAN_WOULD_BLOCK || e == LAN_NO_BUFFER ? SL_EAGAIN
         : e == LAN_IN_PROGRESS || e == LAN_ALREADY ? SL_EALREADY
         : e == LAN_IS_CONN ? SL_EISCONN : e > 0 ? -e : -1;
}

int ic_net_state(void)
{
    /* a fixed address counts as ready without a cable: so both */
    return *(const volatile uint8_t *)IC_NET_LINK && *(const volatile uint8_t *)IC_NET_READY == 1u
        ? IC_NET_STATION_UP : IC_NET_STATION_JOINING;
}

static uint32_t be32(uint32_t at)
{
    const volatile uint8_t *p = (const volatile uint8_t *)at;
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int read_info(struct ic_net_info *i)
{
    if (*(const volatile uint8_t *)IC_NET_SETTINGS) {        /* DHCP: what the server gave */
        i->ip = be32(IC_NET_LEASE);
        i->mask = be32(IC_NET_LEASE + 4u);
        i->gateway = be32(IC_NET_LEASE + 8u);
        i->dns1 = be32(IC_NET_LEASE + 12u);
        i->dns2 = be32(IC_NET_LEASE + 16u);
    } else {                                                 /* typed in: address, mask bits, gateway, DNS 1, 2 */
        uint32_t bits = *(const volatile uint8_t *)(IC_NET_SETTINGS + 5u);
        i->ip = be32(IC_NET_SETTINGS + 1u);
        i->mask = !bits ? 0u : bits >= 32u ? 0xFFFFFFFFu : 0xFFFFFFFFu << (32u - bits);
        i->gateway = be32(IC_NET_SETTINGS + 6u);
        i->dns1 = be32(IC_NET_SETTINGS + 10u);
        i->dns2 = be32(IC_NET_SETTINGS + 14u);
    }
    return 0;
}

int ic_net_info(struct ic_net_info *i)
{
    if (!ic__in_module_thread())
        return IC_NET_E_CONTEXT;
    return read_info(i);
}

/* the firmware's own look-up: the fourth of its names is the one set for each question, under its lock.
 * The firmware waits for the lock without end; a module's thread asks for it every 10 ms instead, where it
 * can be ended. The name is asked for by the firmware's own thread */
#define LAN_NAME      3
#define LAN_NAME_MAX  63u
#define LAN_LOCK_MS   10000u
#define LAN_NAME_MS   4000u
static int lan_resolve(const char *name, uint16_t n, uint32_t *out)
{
    uint32_t sem = *(const volatile uint32_t *)IC_NET_NAME_SEM;
    if (n > LAN_NAME_MAX)
        return IC_NET_E_ARG;
    if (!sem)
        return IC_NET_E_NOT_READY;
    for (uint32_t waited = 0; ((int (*)(uint32_t, uint32_t))IC_NET_SEM_WAIT)(sem, 0) <= 0; waited += NET_STEP_MS) {
        if (ic_module_stopping())
            return IC_NET_E_STOPPING;
        if (waited >= LAN_LOCK_MS)
            return IC_NET_E_TIMEOUT;
        ic_sleep_ms(NET_STEP_MS);
    }
    uint32_t a = 0;
    ((void (*)(uint32_t, const char *, uint32_t))IC_NET_NAME_SET)(LAN_NAME, name, n);
    int r = ((int (*)(uint32_t, uint32_t *, uint32_t))IC_NET_NAME_WAIT)(LAN_NAME, &a, LAN_NAME_MS);
    ((int (*)(uint32_t))IC_NET_SEM_RELEASE)(sem);
    *out = swap32(a);
    return r == 0 ? 0 : r == 1 ? IC_NET_E_NOT_READY : r == 3 ? IC_NET_E_TIMEOUT : IC_NET_E_DRIVER - r;
}
#else
static uint32_t mode_word(void)
{
    return *(volatile uint32_t *)IC_NET_MODE;
}

static uint32_t status_word(void)
{
    return *(volatile uint32_t *)IC_NET_STATUS;
}

int ic_net_state(void)
{
    uint32_t m = mode_word();
    if (m == 2)
        return IC_NET_ACCESS_POINT;
    if (m != 1)
        return IC_NET_OFF;
    uint32_t s = status_word();
    /* the firmware's own condition for using the net (its DNS wrapper 0x2024EA18) */
    if ((s & 2u) && (s & 8u))
        return IC_NET_STATION_UP;
    return IC_NET_STATION_JOINING;
}

static int read_info(struct ic_net_info *i)
{
    typedef int (*address_t)(uint32_t *, uint32_t *, uint32_t *, uint32_t *, uint32_t *);
    i->ip = i->mask = i->gateway = i->dns1 = i->dns2 = 0;
    int r = ((address_t)IC_NET_ADDRESS)(&i->ip, &i->mask, &i->gateway, &i->dns1, &i->dns2);
    return r < 0 ? IC_NET_E_DRIVER + r : 0;
}

int ic_net_info(struct ic_net_info *i)
{
    if (!ic__in_module_thread())
        return IC_NET_E_CONTEXT;
    if (mode_word() != 1 && mode_word() != 2)
        return IC_NET_E_OFF;
    return read_info(i);
}
#endif

/* the owner's condition: never try in the
 * access point mode, nor as a station without an address, a gateway or a DNS
 * server; the value says which is missing */
static int ready(void)
{
    if (!ic__in_module_thread())
        return IC_NET_E_CONTEXT;
    if (ic_module_stopping())
        return IC_NET_E_STOPPING;
    switch (ic_net_state()) {
    case IC_NET_OFF: return IC_NET_E_OFF;
    case IC_NET_ACCESS_POINT: return IC_NET_E_AP_MODE;
    case IC_NET_STATION_JOINING: return IC_NET_E_NOT_READY;
    default: break;
    }
    struct ic_net_info i;
    int r = read_info(&i);
    if (r < 0)
        return r;
    if (!i.ip)
        return IC_NET_E_NOT_READY;
    if (!i.gateway)
        return IC_NET_E_NO_GATEWAY;
    if (!i.dns1 && !i.dns2)
        return IC_NET_E_NO_DNS;
    return 0;
}

int ic_net_resolve(const char *name, uint32_t *ip)
{
#ifndef IC_NET_LAN
    typedef int (*resolve_t)(const char *, uint16_t, uint32_t *, uint8_t);
#endif
    int r = ready();
    if (r < 0)
        return r;
    uint32_t n = 0;
    while (name[n])
        n++;
    if (!n || n > 255)
        return IC_NET_E_ARG;
    uint32_t out = 0;
#ifdef IC_NET_LAN
    r = lan_resolve(name, (uint16_t)n, &out);
    if (r < 0)
        return r;
#else
    r = ((resolve_t)IC_NET_RESOLVE)(name, (uint16_t)n, &out, 2);
    if (r < 0)
        return IC_NET_E_DRIVER + r;
#endif
    if (r > 0 || !out)
        return IC_NET_E_DRIVER;
    *ip = out;
    return 0;
}

static int16_t sd_of(int h)
{
    if (h < 0 || h >= NET_SOCKETS)
        return -1;
    return sock_sd[h];
}

static void close_slot(int h)
{
    typedef int (*close_t)(int16_t);
    int16_t sd = sock_sd[h];
    if (sd < 0)
        return;
    sock_sd[h] = -1;
    ic__net_slots &= ~(1u << h);
    ((close_t)IC_NET_CLOSE)(sd);
}

int ic_tcp_open(uint32_t ip, uint16_t port, uint32_t timeout_ms)
{
    typedef int (*socket_t)(int, int, int);
#ifndef IC_NET_LAN
    typedef int (*setsockopt_t)(int16_t, int16_t, int16_t, const void *, uint16_t);
#endif
    typedef int (*connect_t)(int16_t, const struct sl_sockaddr_in *, int16_t);
    if (!ip || !port)
        return IC_NET_E_ARG;
    int r = ready();
    if (r < 0)
        return r;
#ifdef IC_NET_REFUSE_OWN
    /* never to the radio itself (the owner, 2026-12-25: its remote control is not a module's way to
     * transmit; profile [net] refuse_own) */
    struct ic_net_info own;
    if ((ip >> 24) == 127u || read_info(&own) < 0 || ip == own.ip)
        return IC_NET_E_ARG;
#endif
    int h = -1;
    for (int k = 0; k < NET_SOCKETS; k++)
        if (sock_sd[k] < 0 && !__atomic_test_and_set(&sock_opening[k], __ATOMIC_SEQ_CST)) { h = k; break; }
    if (h < 0)
        return IC_NET_E_HANDLES;
    r = ((socket_t)IC_NET_SOCKET)(2, 1, 6);              /* IPv4, stream, TCP */
#ifdef IC_NET_LAN
    r = lan_answer(r, r);
#endif
    if (r < 0) {
        sock_opening[h] = 0;
        return IC_NET_E_DRIVER + r;
    }
    int16_t sd = (int16_t)r;
    sock_sd[h] = sd;
    ic__net_slots |= 1u << h;
    sock_opening[h] = 0;
#ifdef IC_NET_LAN
    r = lan_answer(sd, ((int (*)(int, int))IC_NET_BLOCKING)(sd, 0));   /* its connect does not wait */
#else
    uint32_t on = 1;
    r = ((setsockopt_t)IC_NET_SETSOCKOPT)(sd, 1, 0x18, &on, 4);   /* SOL_SOCKET, SO_NONBLOCKING */
#endif
    if (r < 0) {
        close_slot(h);
        return IC_NET_E_DRIVER + r;
    }
#ifdef IC_NET_LAN
    struct sl_sockaddr_in a = { 2u << 8 | 16u, (uint16_t)((port >> 8) | (port << 8)), swap32(ip), {0} };
#else
    struct sl_sockaddr_in a = { 2, (uint16_t)((port >> 8) | (port << 8)), swap32(ip), {0} };
#endif
    for (uint32_t waited = 0;; waited += NET_STEP_MS) {
        r = ((connect_t)IC_NET_CONNECT)(sd, &a, (int16_t)sizeof a);
#ifdef IC_NET_LAN
        r = lan_answer(sd, r);
#endif
        if (r >= 0 || r == SL_EISCONN)
            return h;
        if (r != SL_EALREADY) {
            close_slot(h);
            return IC_NET_E_DRIVER + r;
        }
        if (waited >= timeout_ms) {
            close_slot(h);
            return IC_NET_E_TIMEOUT;
        }
        if (ic_module_stopping()) {
            close_slot(h);
            return IC_NET_E_STOPPING;
        }
        ic_sleep_ms(NET_STEP_MS);
    }
}

int ic_tcp_send(int h, const void *buf, uint32_t n, uint32_t timeout_ms)
{
    typedef int (*send_t)(int16_t, const void *, int16_t, int16_t);
    if (!ic__in_module_thread())
        return IC_NET_E_CONTEXT;
    int16_t sd = sd_of(h);
    if (sd < 0)
        return IC_NET_E_ARG;
    const uint8_t *p = buf;
    uint32_t done = 0, waited = 0;
    while (done < n) {
        uint32_t part = n - done > 1400u ? 1400u : n - done;
#ifdef IC_NET_LAN
        int r = lan_answer(sd, ((send_t)IC_NET_SEND)(sd, p + done, (int16_t)part, LAN_DONT_WAIT));
#else
        int r = ((send_t)IC_NET_SEND)(sd, p + done, (int16_t)part, 0);
#endif
        if (r > 0) {
            done += (uint32_t)r;
            continue;
        }
        if (r != SL_EALREADY && r != SL_EAGAIN)
            return done ? (int)done : (r == 0 ? IC_NET_E_CLOSED : IC_NET_E_DRIVER + r);
        if (waited >= timeout_ms || ic_module_stopping())
            return done ? (int)done : IC_NET_E_TIMEOUT;
        ic_sleep_ms(NET_STEP_MS);
        waited += NET_STEP_MS;
    }
    return (int)done;
}

int ic_tcp_recv(int h, void *buf, uint32_t n)
{
    typedef int (*recv_t)(int16_t, void *, int16_t, int16_t);
    if (!ic__in_module_thread())
        return IC_NET_E_CONTEXT;
    int16_t sd = sd_of(h);
    if (sd < 0)
        return IC_NET_E_ARG;
    if (!n)
        return 0;
    if (n > 1400u)
        n = 1400u;
#ifdef IC_NET_LAN
    int r = lan_answer(sd, ((recv_t)IC_NET_RECV)(sd, buf, (int16_t)n, LAN_DONT_WAIT));
#else
    int r = ((recv_t)IC_NET_RECV)(sd, buf, (int16_t)n, 0);
#endif
    if (r > 0)
        return r;
    if (r == SL_EAGAIN)
        return 0;                                   /* nothing yet */
    return r == 0 ? IC_NET_E_CLOSED : IC_NET_E_DRIVER + r;
}

int ic_tcp_close(int h)
{
    if (!ic__in_module_thread())
        return IC_NET_E_CONTEXT;
    if (sd_of(h) < 0)
        return IC_NET_E_ARG;
    close_slot(h);
    return 0;
}

/* the module is taken out (runtime.c ic__module_end): its threads are parked */
void ic__net_end(void)
{
    if (ic__net_slots) {
        ic__net_left++;
        ic_log_u32("sdk.sockets_left_open", ic__net_slots);
    }
    for (int k = 0; k < NET_SOCKETS; k++)
        close_slot(k);
}

#else  /* a profile without [net]: the API says the WLAN is off */

int ic_net_state(void) { return IC_NET_OFF; }
int ic_net_info(struct ic_net_info *i) { (void)i; return IC_NET_E_OFF; }
int ic_net_resolve(const char *name, uint32_t *ip) { (void)name; (void)ip; return IC_NET_E_OFF; }
int ic_tcp_open(uint32_t ip, uint16_t port, uint32_t timeout_ms) { (void)ip; (void)port; (void)timeout_ms; return IC_NET_E_OFF; }
int ic_tcp_send(int h, const void *buf, uint32_t n, uint32_t timeout_ms) { (void)h; (void)buf; (void)n; (void)timeout_ms; return IC_NET_E_ARG; }
int ic_tcp_recv(int h, void *buf, uint32_t n) { (void)h; (void)buf; (void)n; return IC_NET_E_ARG; }
int ic_tcp_close(int h) { (void)h; return IC_NET_E_ARG; }
void ic__net_end(void) {}

#endif
