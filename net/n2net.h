/* n2net: a small TCP/IP stack (Ethernet II, ARP, IPv4, ICMP echo, UDP, TCP,
 * DHCP client, DNS stub resolver). See net/docs/N2NET.md.
 *
 * One struct n2net is one host with one Ethernet interface plus loopback.
 * Calls on the same instance must not overlap. IP addresses and ports are in
 * host byte order everywhere in this interface. Functions return 0 or a count
 * when they succeed and a negative N2NET_E* otherwise (Linux errno values). */
#ifndef N2NET_H
#define N2NET_H

#include "n2net_port.h"

#define N2NET_EAGAIN (-11)
#define N2NET_ENOMEM (-12)
#define N2NET_EINVAL (-22)
#define N2NET_EPIPE (-32)
#define N2NET_EDESTADDRREQ (-89)
#define N2NET_EMSGSIZE (-90)
#define N2NET_ENOPROTOOPT (-92)
#define N2NET_EOPNOTSUPP (-95)
#define N2NET_EADDRINUSE (-98)
#define N2NET_EADDRNOTAVAIL (-99)
#define N2NET_ENETUNREACH (-101)
#define N2NET_ECONNRESET (-104)
#define N2NET_ENOBUFS (-105)
#define N2NET_EISCONN (-106)
#define N2NET_ENOTCONN (-107)
#define N2NET_ETIMEDOUT (-110)
#define N2NET_ECONNREFUSED (-111)
#define N2NET_EHOSTUNREACH (-113)
#define N2NET_EALREADY (-114)
#define N2NET_ENOENT (-2)           /* DNS: no such name or no address */

#define N2NET_STREAM 1
#define N2NET_DGRAM 2

#define N2NET_POLLIN 1u
#define N2NET_POLLOUT 4u
#define N2NET_POLLERR 8u
#define N2NET_POLLHUP 16u

#define N2NET_SHUT_RD 0
#define N2NET_SHUT_WR 1
#define N2NET_SHUT_RDWR 2

#define N2NET_SOL_SOCKET 1
#define N2NET_SO_REUSEADDR 2
#define N2NET_SO_ERROR 4
#define N2NET_IPPROTO_TCP 6
#define N2NET_TCP_NODELAY 1

#define N2NET_IP(a, b, c, d) \
    (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))
#define N2NET_LOOPBACK N2NET_IP(127, 0, 0, 1)

#define N2NET_NEVER 0xffffffffu

struct n2net;

/* Tunables; n2net_create(NULL config) uses the defaults in parentheses. */
struct n2net_config {
    uint32_t tcp_sndbuf;        /* bytes per connection, 2048..65535 (32768) */
    uint32_t tcp_rcvbuf;        /* bytes per connection, 2048..65535 (32768) */
    uint32_t tcp_msl_ms;        /* TIME_WAIT lasts twice this (15000) */
    uint32_t tcp_rto_min_ms;    /* (200) */
    uint32_t tcp_rto_max_ms;    /* (60000) */
    uint32_t tcp_syn_retries;   /* (6) */
    uint32_t tcp_retries;       /* (12) */
    uint32_t tcp_delack_ms;     /* 0 = acknowledge every segment at once (40) */
    uint32_t ip_frag_bytes;     /* memory for incomplete datagrams, 8192..1048576; 0 = fragments are dropped (196608) */
};

enum { N2NET_DOWN, N2NET_DHCP_RUNNING, N2NET_UP };

struct n2net_ifinfo {
    int state;                  /* N2NET_DOWN .. N2NET_UP */
    uint8_t mac[6];
    uint32_t ip, mask, gateway, dns;    /* 0 = none */
    uint32_t lease_s;           /* 0 when configured by hand, 0xffffffff = for ever */
};

struct n2net_stats {
    uint32_t rx_frames, tx_frames, rx_dropped;  /* dropped: malformed, corrupt or not ours */
    uint32_t bad_checksum;
    uint32_t tcp_rx, tcp_tx, tcp_retransmits, tcp_fast_retransmits, tcp_timeouts;
    uint32_t tcp_ooo, tcp_probes, tcp_rst_tx;
    uint32_t ip_frags, ip_reassembled;          /* fragments received, datagrams made of them */
    uint32_t ip_frag_dropped;                   /* fragments refused; also in rx_dropped */
    /* datagrams given up: overlaps, contradictions or too much for one; time; to make room for others */
    uint32_t ip_frag_overlaps, ip_frag_timeouts, ip_frag_evicted;
};

/* ---- instance ---- */
void n2net_default_config(struct n2net_config *c);
struct n2net *n2net_create(const struct n2net_port *port, const uint8_t mac[6],
                           const struct n2net_config *config);
void n2net_destroy(struct n2net *n);        /* silently drops everything, sockets included */
/* One received frame. The buffer is only read during the call. */
void n2net_input(struct n2net *n, const void *frame, uint32_t len);
/* Run the timers that are due at now_ms (a value of the same clock as port->now_ms). */
void n2net_poll(struct n2net *n, uint32_t now_ms);
/* Milliseconds until n2net_poll has something to do; N2NET_NEVER = nothing scheduled.
 * Any other call can bring the moment forward: ask again after each one. */
uint32_t n2net_next_timeout(struct n2net *n);

/* ---- interface ---- */
void n2net_set_static(struct n2net *n, uint32_t ip, uint32_t mask, uint32_t gateway, uint32_t dns);
void n2net_dhcp_start(struct n2net *n);
void n2net_get_ifinfo(const struct n2net *n, struct n2net_ifinfo *i);
const struct n2net_stats *n2net_get_stats(const struct n2net *n);

/* ---- ping and names: start gives a handle >= 0; poll it until it is not
 * EAGAIN, which also releases it. ---- */
int n2net_ping_start(struct n2net *n, uint32_t ip, uint32_t payload, uint32_t timeout_ms);
int n2net_ping_result(struct n2net *n, int id, uint32_t *rtt_ms);
void n2net_ping_cancel(struct n2net *n, int id);
int n2net_dns_start(struct n2net *n, const char *name);     /* also accepts "1.2.3.4" */
int n2net_dns_result(struct n2net *n, int id, uint32_t *ip);
void n2net_dns_cancel(struct n2net *n, int id);

/* ---- sockets: same shape and rules as struct netstack in kernel/net_if.h ---- */
int n2net_open(struct n2net *n, int type, struct n2net_sock **out);
void n2net_close(struct n2net_sock *s);
int n2net_bind(struct n2net_sock *s, uint32_t ip, uint16_t port);
int n2net_listen(struct n2net_sock *s, int backlog);
int n2net_accept(struct n2net_sock *s, struct n2net_sock **out, uint32_t *ip, uint16_t *port);
/* The first call starts; EAGAIN until established, then 0 once, then EISCONN.
 * Over loopback the first call already gives the final result. */
int n2net_connect(struct n2net_sock *s, uint32_t ip, uint16_t port);
int n2net_send(struct n2net_sock *s, const void *buf, uint32_t len);
int n2net_sendto(struct n2net_sock *s, const void *buf, uint32_t len, uint32_t ip, uint16_t port);
int n2net_recvfrom(struct n2net_sock *s, void *buf, uint32_t len, uint32_t *ip, uint16_t *port);
/* Datagram sockets: up to len bytes, from offset off on, of what the next recvfrom will give, which stays.
 * 0 = it is not that long, or there is none. */
int n2net_peek(const struct n2net_sock *s, uint32_t off, void *buf, uint32_t len);
int n2net_shutdown(struct n2net_sock *s, int how);
int n2net_getsockname(struct n2net_sock *s, uint32_t *ip, uint16_t *port);
int n2net_getpeername(struct n2net_sock *s, uint32_t *ip, uint16_t *port);
int n2net_setopt(struct n2net_sock *s, int level, int name, int value);
int n2net_getopt(struct n2net_sock *s, int level, int name, int *value);
uint32_t n2net_pollbits(struct n2net_sock *s);
int n2net_tcp_state(const struct n2net_sock *s);    /* for tests: enum in n2net_int.h */
int n2net_tcp_count(const struct n2net *n);         /* connections alive, orphans included */

#endif
