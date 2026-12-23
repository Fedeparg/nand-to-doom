/* IPv4 (RFC 791, no fragments in or out), ICMP (RFC 792) and ping. */
#include "n2net_int.h"

#define TTL 64
#define LOOP_MAX 128

int n2n_is_local(const struct n2net *n, uint32_t ip)
{
    return (ip >> 24) == 127 || (n->ifc.ip && ip == n->ifc.ip);
}

int n2n_is_broadcast(const struct n2net *n, uint32_t ip)
{
    return ip == BROADCAST || (n->ifc.ip && n->ifc.mask < 0xfffffffeu && ip == (n->ifc.ip | ~n->ifc.mask));
}

uint32_t n2n_next_hop(const struct n2net *n, uint32_t dst)
{
    if (!n->ifc.ip) return 0;
    return ((dst ^ n->ifc.ip) & n->ifc.mask) == 0 ? dst : n->ifc.gateway;
}

uint32_t n2n_route(const struct n2net *n, uint32_t dst)
{
    if (dst == 0 || (dst >= 0xe0000000u && dst != BROADCAST)) return 0; /* no multicast */
    if (n2n_is_local(n, dst)) return (dst >> 24) == 127 ? N2NET_LOOPBACK : dst;
    if (n2n_is_broadcast(n, dst)) return n->ifc.ip;
    return n2n_next_hop(n, dst) ? n->ifc.ip : 0;
}

static int loop_send(struct n2net *n, const uint8_t *ip, uint32_t len)
{
    struct pkt *p;
    if (n->loop_count >= LOOP_MAX || !(p = n2n_pkt(n, ip, len))) return N2NET_ENOBUFS;
    if (n->loop_head) n->loop_tail->next = p;
    else n->loop_head = p;
    n->loop_tail = p;
    n->loop_count++;
    return 0;
}

void n2n_loop_run(struct n2net *n)
{
    struct pkt *p;
    while ((p = n->loop_head) != NULL) {
        n->loop_head = p->next;
        n->loop_count--;
        n2n_ip_input(n, pkt_data(p), p->len, 1);
        n2n_free(n, p);
    }
}

int n2n_ip_output(struct n2net *n, uint32_t src, uint32_t dst, uint32_t proto, uint32_t l4len)
{
    uint8_t *f = n->txbuf, *ip = f + ETH_HLEN;
    uint32_t len = IP_HLEN + l4len, hop;

    ip[0] = 0x45;
    ip[1] = 0;
    put16(ip + 2, len);
    put16(ip + 4, n->ip_id++);
    put16(ip + 6, 0);
    ip[8] = TTL;
    ip[9] = (uint8_t)proto;
    put16(ip + 10, 0);
    put32(ip + 12, src);
    put32(ip + 16, dst);
    put16(ip + 10, n2n_fold(n2n_sum(0, ip, IP_HLEN)));
    if (n2n_is_local(n, dst)) return loop_send(n, ip, len);
    memcpy(f + 6, n->ifc.mac, 6);
    put16(f + 12, ETYPE_IP);
    if (n2n_is_broadcast(n, dst)) {
        memset(f, 0xff, 6);
        n2n_tx(n, f, ETH_HLEN + len);
        return 0;
    }
    hop = n2n_next_hop(n, dst);
    if (!hop) return N2NET_ENETUNREACH;
    return n2n_arp_send(n, hop, f, ETH_HLEN + len);
}

/* ---- ICMP ---- */

static int icmp_send(struct n2net *n, uint32_t src, uint32_t dst, uint32_t type, uint32_t code,
                     uint32_t rest, uint32_t datalen)   /* data already in place */
{
    uint8_t *p = n->txbuf + L4_OFF;
    p[0] = (uint8_t)type;
    p[1] = (uint8_t)code;
    put16(p + 2, 0);
    put32(p + 4, rest);
    put16(p + 2, n2n_fold(n2n_sum(0, p, ICMP_HLEN + datalen)));
    return n2n_ip_output(n, src, dst, PROTO_ICMP, ICMP_HLEN + datalen);
}

/* With the header and 8 more bytes of the culprit; never about broadcasts or
 * other errors (RFC 1122 3.2.2), at most 50 a second. */
void n2n_icmp_error(struct n2net *n, uint32_t type, uint32_t code, const uint8_t *ip, uint32_t len)
{
    uint32_t src = get32(ip + 12), dst = get32(ip + 16), hl = (ip[0] & 15u) * 4;
    uint32_t cut = min32(len, hl + 8);

    if (ip[9] == PROTO_ICMP && (len <= hl || (ip[hl] != 0 && ip[hl] != 8))) return;
    if (n2n_is_broadcast(n, dst) || !n2n_route(n, src) || n2n_is_broadcast(n, src)) return;
    if (tdiff(n->now, n->icmp_err_at) >= 1000 || tdiff(n->now, n->icmp_err_at) < 0) {
        n->icmp_err_at = n->now;
        n->icmp_err_n = 0;
    }
    if (n->icmp_err_n >= 50) return;
    n->icmp_err_n++;
    memcpy(n->txbuf + L4_OFF + ICMP_HLEN, ip, cut);
    icmp_send(n, dst, src, type, code, 0, cut);
}

static void unreachable_received(struct n2net *n, uint32_t code, const uint8_t *q, uint32_t len)
{
    uint32_t hl, src, dst, sport, dport;
    int err, hard;

    if (len < IP_HLEN || (q[0] >> 4) != 4) return;
    hl = (q[0] & 15u) * 4;
    if (hl < IP_HLEN || len < hl + 8) return;
    if (code == 4) return;              /* we only send what any path must take in pieces */
    src = get32(q + 12);
    dst = get32(q + 16);
    if (!n2n_is_local(n, src)) return;
    sport = get16(q + hl);
    dport = get16(q + hl + 2);
    hard = code == 2 || code == 3;
    err = hard ? N2NET_ECONNREFUSED : code == 0 ? N2NET_ENETUNREACH : N2NET_EHOSTUNREACH;
    if (q[9] == PROTO_UDP) n2n_udp_error(n, src, sport, dst, dport, err);
    if (q[9] == PROTO_TCP) n2n_tcp_error(n, src, sport, dst, dport, get32(q + hl + 4), err, hard);
}

static void ping_reply(struct n2net *n, uint32_t src, uint32_t rest, uint32_t datalen)
{
    int i;
    for (i = 0; i < PING_SLOTS; i++) {
        struct ping *g = &n->ping[i];
        if (!g->used || g->done || g->ip != src || rest != ((uint32_t)g->id << 16 | 1)) continue;
        if (datalen != g->len) continue;
        g->done = 1;
        g->result = 0;
        g->rtt = n->now - g->sent;
        g->timer.on = 0;
        n2n_wake(n, NULL);
    }
}

static void icmp_input(struct n2net *n, uint32_t src, uint32_t dst, const uint8_t *p, uint32_t len)
{
    if (len < ICMP_HLEN) {
        n->st.rx_dropped++;
        return;
    }
    if (n2n_fold(n2n_sum(0, p, len)) != 0) {
        n->st.rx_dropped++;
        n->st.bad_checksum++;
        return;
    }
    if (p[0] == 8 && p[1] == 0) {
        if (n2n_is_broadcast(n, dst) || n2n_is_broadcast(n, src) || !n2n_route(n, src)) return;
        /* we make no fragments: of a longer one, only what fits returns (RFC 1122 3.2.2.6) */
        len = min32(len - ICMP_HLEN, ICMP_MAX);
        memcpy(n->txbuf + L4_OFF + ICMP_HLEN, p + ICMP_HLEN, len);
        icmp_send(n, dst, src, 0, 0, get32(p + 4), len);
    } else if (p[0] == 0 && p[1] == 0) {
        ping_reply(n, src, get32(p + 4), len - ICMP_HLEN);
    } else if (p[0] == 3) {
        unreachable_received(n, p[1], p + ICMP_HLEN, len - ICMP_HLEN);
    }
}

/* ---- input ---- */

/* A whole datagram, with a valid header of hl bytes, total bytes in all: perhaps more than any frame carries. */
static void ip_deliver(struct n2net *n, const uint8_t *p, uint32_t hl, uint32_t total)
{
    uint32_t src = get32(p + 12), dst = get32(p + 16), len = total - hl;
    const uint8_t *l4 = p + hl;

    switch (p[9]) {
    case PROTO_ICMP: icmp_input(n, src, dst, l4, len); break;
    case PROTO_UDP: n2n_udp_input(n, src, dst, p, l4, len); break;
    case PROTO_TCP:
        if (n2n_is_broadcast(n, dst)) n->st.rx_dropped++;
        else n2n_tcp_input(n, src, dst, l4, len);
        break;
    default: n2n_icmp_error(n, 3, 2, p, total);
    }
}

void n2n_ip_input(struct n2net *n, const uint8_t *p, uint32_t len, int looped)
{
    uint32_t hl, total, src, dst, proto;

    if (len < IP_HLEN || (p[0] >> 4) != 4) goto bad;
    hl = (p[0] & 15u) * 4;
    total = get16(p + 2);
    if (hl < IP_HLEN || total < hl || total > len) goto bad;
    if (n2n_fold(n2n_sum(0, p, hl)) != 0) {
        n->st.bad_checksum++;
        goto bad;
    }
    if (get16(p + 6) & 0x3fff) goto bad;        /* a fragment: not supported */
    src = get32(p + 12);
    dst = get32(p + 16);
    proto = p[9];
    if (!looped) {
        if (n2n_is_local(n, src) || (dst >> 24) == 127 || src >= 0xe0000000u) goto bad;
        if (n2n_is_broadcast(n, src)) goto bad;
        /* before we have an address, only the DHCP client listens */
        if (!n->ifc.ip && proto != PROTO_UDP) goto bad;
        if (!n->ifc.ip && n->dhcp.state == DH_OFF) goto bad;
        if (n->ifc.ip && !n2n_is_local(n, dst) && !n2n_is_broadcast(n, dst)) goto bad;
    }
    ip_deliver(n, p, hl, total);
    return;
bad:
    n->st.rx_dropped++;
}

/* ---- ping client ---- */

int n2net_ping_start(struct n2net *n, uint32_t ip, uint32_t payload, uint32_t timeout_ms)
{
    int i, r;
    uint32_t src, k;
    struct ping *g;

    if (payload > ICMP_MAX) return N2NET_EMSGSIZE;
    n2n_enter(n);
    r = N2NET_ENOBUFS;
    for (i = 0; i < PING_SLOTS; i++)
        if (!n->ping[i].used) break;
    if (i == PING_SLOTS) goto out;
    r = N2NET_ENETUNREACH;
    src = n2n_route(n, ip);
    if (!src || n2n_is_broadcast(n, ip)) goto out;
    g = &n->ping[i];
    memset(g, 0, sizeof *g);
    g->used = 1;
    g->ip = ip;
    g->id = (uint16_t)n2n_random(n);
    g->len = payload;
    g->sent = n->now;
    g->result = N2NET_ETIMEDOUT;
    n2n_timer(n, &g->timer, timeout_ms);
    for (k = 0; k < payload; k++) n->txbuf[L4_OFF + ICMP_HLEN + k] = (uint8_t)k;
    r = icmp_send(n, src, ip, 8, 0, (uint32_t)g->id << 16 | 1, payload);
    if (r < 0) g->used = 0;
    else r = i;
    if (r < 0) g->timer.on = 0;
out:
    n2n_leave(n);
    return r;
}

void n2net_ping_cancel(struct n2net *n, int id)
{
    if (id >= 0 && id < PING_SLOTS) memset(&n->ping[id], 0, sizeof n->ping[id]);
}

int n2net_ping_result(struct n2net *n, int id, uint32_t *rtt_ms)
{
    int r;
    if (id < 0 || id >= PING_SLOTS || !n->ping[id].used) return N2NET_EINVAL;
    if (!n->ping[id].done) return N2NET_EAGAIN;
    r = n->ping[id].result;
    if (rtt_ms) *rtt_ms = n->ping[id].rtt;
    n2net_ping_cancel(n, id);
    return r;
}

void n2n_ping_timers(struct n2net *n)
{
    int i;
    for (i = 0; i < PING_SLOTS; i++) {
        struct ping *g = &n->ping[i];
        if (!n2n_due(n, &g->timer)) continue;
        g->timer.on = 0;
        g->done = 1;
        n2n_wake(n, NULL);
    }
}
