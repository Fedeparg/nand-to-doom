/* IPv4 (RFC 791; fragments are put together, never made), ICMP (RFC 792) and ping. */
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

/* ---- reassembly ----
 * Pieces are kept apart until the datagram is whole. None may overlap another, so it
 * is whole when its end is known and the lengths add up to it. An overlap that is not
 * an exact copy comes from no correct sender: the datagram is lost, and its slot stays
 * until the timer, so that the rest of it is not taken for a new one (RFC 5722). */

static uint32_t header_len(const uint8_t *ip) { return (ip[0] & 15u) * 4; }
static uint32_t piece_len(struct pkt *k) { return k->len - header_len(pkt_data(k)); }

static void frag_drop_pieces(struct n2net *n, struct frag *f)
{
    n2n_free_queue(n, &f->pieces);
    n->frag_cost -= f->cost;
    f->cost = f->count = f->have = f->end = 0;
}

static void frag_free(struct n2net *n, struct frag *f)
{
    frag_drop_pieces(n, f);
    f->state = FRAG_FREE;
    f->timer.on = 0;
}

static void frag_poison(struct n2net *n, struct frag *f)
{
    frag_drop_pieces(n, f);
    f->state = FRAG_DEAD;
}

/* The slot in use whose time ends first, other than `not`; with_pieces: that holds memory. */
static struct frag *frag_oldest(struct n2net *n, const struct frag *not, int with_pieces)
{
    struct frag *f, *best = NULL;
    for (f = n->frag; f < n->frag + FRAG_SLOTS; f++) {
        if (f->state == FRAG_FREE || f == not || (with_pieces && !f->cost)) continue;
        if (!best || tdiff(f->timer.at, best->timer.at) < 0) best = f;
    }
    return best;
}

/* The slot of this packet's datagram, a new one if need be; NULL = no memory for the table. */
static struct frag *frag_slot(struct n2net *n, const uint8_t *ip)
{
    uint32_t src = get32(ip + 12), dst = get32(ip + 16), id = get16(ip + 4);
    struct frag *f, *unused = NULL;

    if (!n->frag && !(n->frag = n2n_alloc(n, FRAG_SLOTS * (uint32_t)sizeof *n->frag))) return NULL;
    for (f = n->frag; f < n->frag + FRAG_SLOTS; f++) {
        if (f->state == FRAG_FREE) {
            if (!unused) unused = f;
        } else if (f->id == id && f->src == src && f->dst == dst && f->proto == ip[9]) {
            return f;
        }
    }
    if (!unused) {
        unused = frag_oldest(n, NULL, 0);
        frag_free(n, unused);
        n->st.ip_frag_evicted++;
    }
    f = unused;
    f->src = src;
    f->dst = dst;
    f->id = (uint16_t)id;
    f->proto = ip[9];
    f->state = FRAG_OPEN;
    n2n_timer(n, &f->timer, FRAG_TIMEOUT_MS);
    return f;
}

/* All of it is here. The header is that of the first piece. */
static void frag_deliver(struct n2net *n, struct frag *f)
{
    const uint8_t *first = pkt_data(f->pieces);
    uint32_t hl = header_len(first), total = hl + f->end;
    /* not n2n_pkt, whose header would push 64 KiB into the next size of block */
    uint8_t *d = total <= 65535 ? n->port.alloc(n->port.ctx, total) : NULL;
    struct pkt *k;

    if (d) {
        memcpy(d, first, hl);
        put16(d + 2, total);
        put16(d + 6, 0);
        put16(d + 10, 0);
        put16(d + 10, n2n_fold(n2n_sum(0, d, hl)));
        for (k = f->pieces; k; k = k->next)
            memcpy(d + hl + k->off, pkt_data(k) + header_len(pkt_data(k)), piece_len(k));
        n->st.ip_reassembled++;
    } else {
        n->st.rx_dropped++;
    }
    frag_free(n, f);            /* first: what follows may be anything */
    if (d) ip_deliver(n, d, hl, total);
    n2n_free(n, d);
}

/* A fragment for us, with a valid header of hl bytes, total bytes in all. */
static void frag_input(struct n2net *n, const uint8_t *ip, uint32_t hl, uint32_t total)
{
    uint32_t off = (get16(ip + 6) & 0x1fffu) * 8, len = total - hl, end = off + len, cost = total + PKT_COST;
    uint32_t more = get16(ip + 6) & 0x2000u, qlen;
    struct frag *f, *victim;
    struct pkt **pp, *q, *k;

    n->st.ip_frags++;
    if (!len || (more && len % 8) || end > 65535 - IP_HLEN) goto drop;
    if (ip[9] == PROTO_TCP) {
        /* a header in two pieces is only good for deceiving filters (RFC 1858, 3128) */
        if (off == 8 || (off == 0 && len < TCP_HLEN) || n2n_is_broadcast(n, get32(ip + 16))) goto drop;
    } else if (ip[9] != PROTO_UDP && ip[9] != PROTO_ICMP) {
        if (off == 0) n2n_icmp_error(n, 3, 2, ip, total);
        goto drop;
    }
    /* Port and identifier protect only the first piece of an answer to the resolver: the rest could be anybody's.
     * Its answers have at most 512 bytes, so no real network cuts them. */
    if (ip[9] == PROTO_UDP && off == 0 &&
        n2n_dns_waits(n, get32(ip + 12), get16(ip + hl), get16(ip + hl + 2))) goto drop;
    f = frag_slot(n, ip);
    if (!f || f->state == FRAG_DEAD) goto drop;

    /* q: the first piece that ends after this one starts */
    for (pp = &f->pieces; (q = *pp) != NULL && q->off + piece_len(q) <= off; pp = &q->next) {}
    if (q && q->off < end) {
        qlen = piece_len(q);
        if (q->off == off && qlen == len && (get16(pkt_data(q) + 6) & 0x2000u) == more &&
            memcmp(pkt_data(q) + header_len(pkt_data(q)), ip + hl, len) == 0)
            return;             /* the same again */
        goto poison;
    }
    /* one end only, and nothing beyond it */
    if ((!more && q) || (f->end && end > f->end)) goto poison;
    if (f->count == FRAG_PIECES) goto poison;
    while (n->frag_cost + cost > n->cfg.ip_frag_bytes) {
        victim = frag_oldest(n, f, 1);
        if (!victim) goto poison;       /* too long all by itself */
        frag_free(n, victim);
        n->st.ip_frag_evicted++;
    }
    k = n2n_pkt(n, ip, total);
    if (!k) {                   /* as if lost: a copy may come */
        if (!f->pieces) frag_free(n, f);
        goto drop;
    }
    k->off = off;
    k->next = q;
    *pp = k;
    f->count++;
    f->have += len;
    f->cost += cost;
    n->frag_cost += cost;
    if (!more) f->end = end;
    if (f->end && f->have == f->end) frag_deliver(n, f);
    return;
poison:
    n->st.ip_frag_overlaps++;
    frag_poison(n, f);
drop:
    n->st.ip_frag_dropped++;
    n->st.rx_dropped++;
}

/* Time Exceeded goes only to the sender of a datagram whose start is here (RFC 1122 3.3.2). */
void n2n_frag_timers(struct n2net *n)
{
    struct frag *f;
    for (f = n->frag; f && f < n->frag + FRAG_SLOTS; f++) {
        if (!n2n_due(n, &f->timer)) continue;
        if (f->state == FRAG_OPEN) {
            n->st.ip_frag_timeouts++;
            if (f->pieces->off == 0) n2n_icmp_error(n, 11, 1, pkt_data(f->pieces), f->pieces->len);
        }
        frag_free(n, f);
    }
}

void n2n_frag_flush(struct n2net *n)
{
    struct frag *f;
    for (f = n->frag; f && f < n->frag + FRAG_SLOTS; f++) frag_free(n, f);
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
    if (get16(p + 6) & 0x3fff) {
        /* we send none to ourselves, and what DHCP needs fits in a frame */
        if (looped || !n->ifc.ip || !n->cfg.ip_frag_bytes) goto bad;
        frag_input(n, p, hl, total);
    } else {
        ip_deliver(n, p, hl, total);
    }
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
