/* Internals of n2net, shared by its source files only. */
#ifndef N2NET_INT_H
#define N2NET_INT_H

#include "n2net.h"

/* C99 7.1.4 lets a program declare these itself; a freestanding embedder has
 * no <string.h>. */
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);

#define ETH_HLEN 14u
#define IP_HLEN 20u
#define UDP_HLEN 8u
#define TCP_HLEN 20u
#define ICMP_HLEN 8u
#define IP_MTU 1500u
#define FRAME_MAX (ETH_HLEN + IP_MTU)
#define UDP_MAX (IP_MTU - IP_HLEN - UDP_HLEN)
#define ICMP_MAX (IP_MTU - IP_HLEN - ICMP_HLEN)     /* data of an echo */

#define ETYPE_IP 0x0800u
#define ETYPE_ARP 0x0806u
#define PROTO_ICMP 1u
#define PROTO_TCP 6u
#define PROTO_UDP 17u

#define BROADCAST 0xffffffffu

/* ---- byte order ---- */
static inline uint32_t get16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }
static inline uint32_t get32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static inline void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
static inline void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static inline uint32_t min32(uint32_t a, uint32_t b) { return a < b ? a : b; }
static inline uint32_t max32(uint32_t a, uint32_t b) { return a > b ? a : b; }

/* ---- timers: deadlines on the wrapping millisecond clock ---- */
struct timer {
    uint32_t at;
    uint8_t on;
};
static inline int32_t tdiff(uint32_t a, uint32_t b) { return (int32_t)(a - b); }

/* ---- ARP ---- */
#define ARP_ENTRIES 16
#define ARP_QUEUE 8             /* packets waiting for one address */
struct pkt {
    struct pkt *next;
    uint32_t len;
    uint32_t src_ip;            /* datagram queues only */
    uint16_t src_port;
    uint32_t off;               /* fragments only: offset in the datagram */
};
/* The bytes follow the header. */
static inline uint8_t *pkt_data(struct pkt *p) { return (uint8_t *)(p + 1); }

enum { ARP_FREE, ARP_WAIT, ARP_VALID };
struct arp_entry {
    uint32_t ip;
    uint32_t used;              /* arp_clock at the last use */
    struct timer timer;         /* WAIT: next request; VALID: expiry */
    struct pkt *queue;          /* WAIT: complete frames without a destination MAC */
    uint8_t mac[6];
    uint8_t state, tries, queued;
};

/* ---- reassembly (RFC 791, 1122 3.3.2) ---- */
#define FRAG_SLOTS 32           /* datagrams at once */
#define FRAG_PIECES 128         /* per datagram: 64 KiB over a path with an MTU of 576 takes 119 */
#define FRAG_TIMEOUT_MS 60000u  /* from the first fragment to arrive; never extended */
enum { FRAG_FREE, FRAG_OPEN, FRAG_DEAD };       /* DEAD: overlaps were seen, what is still to come is dropped */
struct frag {
    uint32_t src, dst;
    uint16_t id;
    uint8_t proto, state;
    uint32_t end;               /* length of the whole; 0 until the last piece is here */
    uint32_t have, count, cost; /* payload bytes, pieces, memory charged */
    struct timer timer;
    struct pkt *pieces;         /* by offset, none overlaps; each a whole IP packet, header included */
};

/* ---- ping and DNS slots ---- */
#define PING_SLOTS 4
struct ping {
    uint8_t used, done;
    int result;
    uint32_t ip, sent, rtt, len;
    uint16_t id;
    struct timer timer;
};

#define DNS_SLOTS 4
#define DNS_NAME_MAX 255
struct dns_query {
    uint8_t used, done, tries;
    int result;
    uint32_t ip;
    uint16_t id, port;
    uint32_t qlen;
    struct timer timer;
    uint8_t qname[DNS_NAME_MAX + 1];    /* wire format, lower case */
};

/* ---- DHCP ---- */
enum { DH_OFF, DH_SELECTING, DH_REQUESTING, DH_BOUND, DH_RENEWING, DH_REBINDING };
struct dhcp {
    uint8_t state, tries;
    uint32_t xid, server, offered, started, asked, lease_start;
    uint32_t lease_s, t1_s, t2_s;
    struct timer timer;
};

/* ---- sockets ---- */
enum tcp_state {
    T_CLOSED, T_LISTEN, T_SYN_SENT, T_SYN_RCVD, T_ESTABLISHED, T_FIN_WAIT_1, T_FIN_WAIT_2,
    T_CLOSE_WAIT, T_CLOSING, T_LAST_ACK, T_TIME_WAIT
};

struct ring {
    uint8_t *buf;               /* allocated when first needed */
    uint32_t cap, start, len;
};

#define OOO_MAX 16
struct range { uint32_t from, to; };    /* sequence numbers, [from, to) */

struct n2net_sock {
    struct n2net *n;
    struct n2net_sock *next;
    uint8_t type;
    uint8_t bound, reuse, nodelay, auto_lip;
    uint8_t rd_shut;
    int error;                  /* pending, reported once */
    uint32_t lip, rip;          /* lip 0 = any; rip 0 = not connected */
    uint16_t lport, rport;

    /* UDP */
    struct pkt *rxq;
    uint32_t rxq_bytes;         /* PKT_COST more per datagram than their data */
#define PKT_COST 64u

    /* TCP */
    uint8_t state;
    uint8_t orphan;             /* the application has closed it */
    uint8_t connecting;         /* connect() has not reported the outcome yet */
    uint8_t conn_failed;
    uint8_t fin_queued;         /* FIN goes after everything in snd */
    uint8_t ack_now, ack_segs;
    uint8_t in_recovery, timing;
    uint8_t dupacks, retries, backoff;
    uint8_t from_listen;
    uint8_t dead;               /* freed when the outermost call returns */

    struct ring snd, rcv;
    uint32_t iss, snd_una, snd_nxt, snd_max, snd_wnd, snd_wl1, snd_wl2, max_wnd;
    uint32_t recover;
    uint32_t lt_from;           /* snd_max at the first duplicate ACK */
    uint32_t cwnd, ssthresh, mss;
    uint32_t irs, rcv_nxt, rcv_adv;
    struct range ooo[OOO_MAX];
    uint32_t nooo;
    uint32_t empty_at, empty_n; /* rate limit for ACKs that answer empty segments */
    uint8_t fin_seen;           /* a FIN was received at fin_seq, perhaps ahead of data */
    uint32_t fin_seq;
    int32_t srtt, rttvar;       /* srtt * 8, rttvar * 4, ms */
    uint32_t rto, rtt_seq, rtt_start;
    struct timer rexmt;         /* retransmission, or persist when nothing is in flight */
    struct timer delack;
    struct timer life;          /* TIME_WAIT, orphaned FIN_WAIT_2 */

    /* listener: children not yet accepted; child: its listener */
    struct n2net_sock *parent;
    struct n2net_sock *acceptq, *acceptq_next;
    uint32_t backlog, nchildren;
};

/* ---- instance ---- */
struct n2net {
    struct n2net_port port;
    struct n2net_config cfg;
    struct n2net_ifinfo ifc;
    struct n2net_stats st;
    uint32_t now;               /* refreshed at every entry point */
    uint32_t depth;             /* nesting of enter() */
    uint16_t ip_id;
    uint16_t next_port;
    struct arp_entry arp[ARP_ENTRIES];
    uint32_t arp_clock;         /* counts uses, for replacement */
    struct ping ping[PING_SLOTS];
    struct dns_query dns[DNS_SLOTS];
    struct dhcp dhcp;
    struct n2net_sock *socks;
    uint32_t ndead;
    struct pkt *loop_head, *loop_tail;  /* packets to ourselves (from the IP header on) */
    uint32_t loop_count;
    uint32_t icmp_err_at, icmp_err_n;   /* rate limit for generated errors */
    struct frag *frag;          /* FRAG_SLOTS of them, allocated by the first fragment ever */
    uint32_t frag_cost;         /* sum of their costs, never above cfg.ip_frag_bytes */
    uint8_t txbuf[FRAME_MAX + 2];       /* the packet being built */
};

/* core.c */
void n2n_enter(struct n2net *n);
void n2n_leave(struct n2net *n);
void *n2n_alloc(struct n2net *n, uint32_t size);        /* zeroed */
void n2n_free(struct n2net *n, void *p);
void n2n_free_queue(struct n2net *n, struct pkt **q);
struct pkt *n2n_pkt(struct n2net *n, const uint8_t *data, uint32_t len);
uint32_t n2n_random(struct n2net *n);
void n2n_wake(struct n2net *n, struct n2net_sock *s);
void n2n_timer(struct n2net *n, struct timer *t, uint32_t ms);
int n2n_due(const struct n2net *n, const struct timer *t);
uint32_t n2n_sum(uint32_t sum, const uint8_t *p, uint32_t len);
uint32_t n2n_fold(uint32_t sum);        /* complemented, 16 bits */
uint32_t n2n_pseudo(uint32_t src, uint32_t dst, uint32_t proto, uint32_t len);
void n2n_tx(struct n2net *n, const uint8_t *frame, uint32_t len);

/* arp.c */
void n2n_arp_input(struct n2net *n, const uint8_t *p, uint32_t len);
void n2n_arp_announce(struct n2net *n);
void n2n_arp_flush(struct n2net *n);
void n2n_arp_timers(struct n2net *n);
/* Send a frame whose bytes from ETH_HLEN on are ready, to a host on our network. */
int n2n_arp_send(struct n2net *n, uint32_t next_hop, uint8_t *frame, uint32_t len);

/* ip.c: transport headers and payload are built in n->txbuf at L4_OFF */
#define L4_OFF (ETH_HLEN + IP_HLEN)
void n2n_ip_input(struct n2net *n, const uint8_t *p, uint32_t len, int looped);
int n2n_ip_output(struct n2net *n, uint32_t src, uint32_t dst, uint32_t proto, uint32_t l4len);
int n2n_is_local(const struct n2net *n, uint32_t ip);
int n2n_is_broadcast(const struct n2net *n, uint32_t ip);
/* Source address for a destination: 0 = unreachable. */
uint32_t n2n_route(const struct n2net *n, uint32_t dst);
void n2n_loop_run(struct n2net *n);
/* ICMP error about the received packet ip (header included, len bytes). */
void n2n_icmp_error(struct n2net *n, uint32_t type, uint32_t code, const uint8_t *ip, uint32_t len);
void n2n_ping_timers(struct n2net *n);
void n2n_frag_timers(struct n2net *n);
void n2n_frag_flush(struct n2net *n);

/* udp.c */
void n2n_udp_input(struct n2net *n, uint32_t src, uint32_t dst, const uint8_t *ip,
                   const uint8_t *p, uint32_t len);
int n2n_udp_send(struct n2net *n, uint32_t src, uint32_t sport, uint32_t dst, uint32_t dport,
                 const uint8_t *data, uint32_t len);    /* data may already be in place */
void n2n_udp_error(struct n2net *n, uint32_t lip, uint32_t lport, uint32_t rip, uint32_t rport, int err);

/* tcp.c */
void n2n_tcp_input(struct n2net *n, uint32_t src, uint32_t dst, const uint8_t *p, uint32_t len);
void n2n_tcp_timers(struct n2net_sock *s);
int n2n_tcp_connect(struct n2net_sock *s);
int n2n_tcp_send(struct n2net_sock *s, const uint8_t *buf, uint32_t len);
int n2n_tcp_recv(struct n2net_sock *s, uint8_t *buf, uint32_t len);
void n2n_tcp_shutdown(struct n2net_sock *s, int how);
void n2n_tcp_close(struct n2net_sock *s);
void n2n_tcp_error(struct n2net *n, uint32_t lip, uint32_t lport, uint32_t rip, uint32_t rport,
                   uint32_t seq, int err, int hard);
void n2n_tcp_unreachable(struct n2net *n, uint32_t next_hop);   /* ARP gave up */
void n2n_tcp_address_change(struct n2net *n);

/* sock.c */
struct n2net_sock *n2n_sock_new(struct n2net *n, int type);
void n2n_sock_free(struct n2net_sock *s);       /* deferred to n2n_leave */
void n2n_sock_reap(struct n2net *n);
uint32_t n2n_next_hop(const struct n2net *n, uint32_t dst);

/* dhcp.c, dns.c */
void n2n_dhcp_input(struct n2net *n, const uint8_t *p, uint32_t len);
void n2n_dhcp_timers(struct n2net *n);
int n2n_dns_input(struct n2net *n, uint32_t src, uint32_t sport, uint32_t dport,
                  const uint8_t *p, uint32_t len);      /* 1 = it was for the resolver */
/* Is a datagram with these ports the answer to a question of the resolver? */
int n2n_dns_waits(const struct n2net *n, uint32_t src, uint32_t sport, uint32_t dport);
void n2n_dns_timers(struct n2net *n);
void n2n_config_changed(struct n2net *n);

#endif
