/* Instance, memory, clock, checksums, Ethernet demultiplexing. */
#include "n2net_int.h"

void n2net_default_config(struct n2net_config *c)
{
    c->tcp_sndbuf = 32768;
    c->tcp_rcvbuf = 32768;
    c->tcp_msl_ms = 15000;
    c->tcp_rto_min_ms = 200;
    c->tcp_rto_max_ms = 60000;
    c->tcp_syn_retries = 6;
    c->tcp_retries = 12;
    c->tcp_delack_ms = 40;
    c->ip_frag_bytes = 196608;
}

static uint32_t clamp(uint32_t v, uint32_t lo, uint32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

struct n2net *n2net_create(const struct n2net_port *port, const uint8_t mac[6],
                           const struct n2net_config *config)
{
    struct n2net *n = port->alloc(port->ctx, (uint32_t)sizeof *n);
    if (!n) return NULL;
    memset(n, 0, sizeof *n);
    n->port = *port;
    if (config) n->cfg = *config;
    else n2net_default_config(&n->cfg);
    n->cfg.tcp_sndbuf = clamp(n->cfg.tcp_sndbuf, 2048, 65535);
    n->cfg.tcp_rcvbuf = clamp(n->cfg.tcp_rcvbuf, 2048, 65535);
    n->cfg.tcp_rto_min_ms = clamp(n->cfg.tcp_rto_min_ms, 10, 10000);
    n->cfg.tcp_rto_max_ms = clamp(n->cfg.tcp_rto_max_ms, n->cfg.tcp_rto_min_ms, 240000);
    n->cfg.tcp_msl_ms = clamp(n->cfg.tcp_msl_ms, 1, 240000);
    n->cfg.tcp_syn_retries = clamp(n->cfg.tcp_syn_retries, 1, 30);
    n->cfg.tcp_retries = clamp(n->cfg.tcp_retries, 1, 60);
    if (n->cfg.ip_frag_bytes) n->cfg.ip_frag_bytes = clamp(n->cfg.ip_frag_bytes, 8192, 1u << 20);
    memcpy(n->ifc.mac, mac, 6);
    n->now = port->now_ms(port->ctx);
    n->ip_id = (uint16_t)n2n_random(n);
    n->next_port = (uint16_t)n2n_random(n);
    return n;
}

void n2net_destroy(struct n2net *n)
{
    struct n2net_sock *s;
    for (s = n->socks; s; s = s->next) n2n_sock_free(s);
    n2n_sock_reap(n);
    n2n_arp_flush(n);
    n2n_free_queue(n, &n->loop_head);
    n2n_frag_flush(n);
    n2n_free(n, n->frag);
    n->port.free(n->port.ctx, n);
}

/* Every public entry point runs between these two. Packets to ourselves are
 * queued meanwhile and processed at the end, so no input runs inside another. */
void n2n_enter(struct n2net *n)
{
    if (n->depth++ == 0) n->now = n->port.now_ms(n->port.ctx);
}

void n2n_leave(struct n2net *n)
{
    if (n->depth == 1) {
        n2n_loop_run(n);
        if (n->ndead) n2n_sock_reap(n);
    }
    n->depth--;
}

void *n2n_alloc(struct n2net *n, uint32_t size)
{
    void *p = n->port.alloc(n->port.ctx, size);
    if (p) memset(p, 0, size);
    return p;
}

void n2n_free(struct n2net *n, void *p)
{
    if (p) n->port.free(n->port.ctx, p);
}

void n2n_free_queue(struct n2net *n, struct pkt **q)
{
    while (*q) {
        struct pkt *p = *q;
        *q = p->next;
        n2n_free(n, p);
    }
}

struct pkt *n2n_pkt(struct n2net *n, const uint8_t *data, uint32_t len)
{
    struct pkt *p = n->port.alloc(n->port.ctx, (uint32_t)sizeof *p + len);
    if (!p) return NULL;
    memset(p, 0, sizeof *p);
    p->len = len;
    if (len) memcpy(pkt_data(p), data, len);
    return p;
}

uint32_t n2n_random(struct n2net *n) { return n->port.random(n->port.ctx); }
void n2n_wake(struct n2net *n, struct n2net_sock *s) { n->port.wakeup(n->port.ctx, s); }

void n2n_timer(struct n2net *n, struct timer *t, uint32_t ms)
{
    t->at = n->now + ms;
    t->on = 1;
}

int n2n_due(const struct n2net *n, const struct timer *t) { return t->on && tdiff(n->now, t->at) >= 0; }

/* Internet checksum (RFC 1071): running sum of big-endian 16-bit words. Only
 * the last piece of a packet may have an odd length. */
uint32_t n2n_sum(uint32_t sum, const uint8_t *p, uint32_t len)
{
    while (len >= 2) {
        sum += get16(p);
        p += 2;
        len -= 2;
    }
    if (len) sum += (uint32_t)p[0] << 8;
    return sum;
}

uint32_t n2n_fold(uint32_t sum)
{
    sum = (sum >> 16) + (sum & 0xffff);
    sum += sum >> 16;
    return ~sum & 0xffff;
}

uint32_t n2n_pseudo(uint32_t src, uint32_t dst, uint32_t proto, uint32_t len)
{
    return (src >> 16) + (src & 0xffff) + (dst >> 16) + (dst & 0xffff) + proto + len;
}

void n2n_tx(struct n2net *n, const uint8_t *frame, uint32_t len)
{
    n->st.tx_frames++;
    n->port.tx(n->port.ctx, frame, len);
}

void n2net_input(struct n2net *n, const void *frame, uint32_t len)
{
    static const uint8_t ones[6] = { 255, 255, 255, 255, 255, 255 };
    const uint8_t *p = frame;

    n2n_enter(n);
    n->st.rx_frames++;
    if (len < ETH_HLEN || len > FRAME_MAX || (memcmp(p, n->ifc.mac, 6) != 0 && memcmp(p, ones, 6) != 0)) {
        n->st.rx_dropped++;
    } else {
        switch (get16(p + 12)) {
        case ETYPE_IP: n2n_ip_input(n, p + ETH_HLEN, len - ETH_HLEN, 0); break;
        case ETYPE_ARP: n2n_arp_input(n, p + ETH_HLEN, len - ETH_HLEN); break;
        default: n->st.rx_dropped++;
        }
    }
    n2n_leave(n);
}

void n2net_poll(struct n2net *n, uint32_t now_ms)
{
    struct n2net_sock *s;

    n2n_enter(n);
    n->now = now_ms;
    n2n_arp_timers(n);
    n2n_dhcp_timers(n);
    n2n_ping_timers(n);
    n2n_frag_timers(n);
    n2n_dns_timers(n);
    /* sockets are only added at the head and freed in n2n_leave */
    for (s = n->socks; s; s = s->next)
        if (s->type == N2NET_STREAM && !s->dead) n2n_tcp_timers(s);
    n2n_leave(n);
}

static void earliest(const struct n2net *n, const struct timer *t, uint32_t *best)
{
    int32_t d;
    if (!t->on) return;
    d = tdiff(t->at, n->now);
    *best = min32(*best, d > 0 ? (uint32_t)d : 0);
}

uint32_t n2net_next_timeout(struct n2net *n)
{
    uint32_t best = N2NET_NEVER;
    const struct n2net_sock *s;
    int i;

    n->now = n->port.now_ms(n->port.ctx);
    for (i = 0; i < ARP_ENTRIES; i++) earliest(n, &n->arp[i].timer, &best);
    for (i = 0; i < PING_SLOTS; i++) earliest(n, &n->ping[i].timer, &best);
    for (i = 0; i < DNS_SLOTS; i++) earliest(n, &n->dns[i].timer, &best);
    for (i = 0; n->frag && i < FRAG_SLOTS; i++) earliest(n, &n->frag[i].timer, &best);
    earliest(n, &n->dhcp.timer, &best);
    for (s = n->socks; s; s = s->next) {
        earliest(n, &s->rexmt, &best);
        earliest(n, &s->delack, &best);
        earliest(n, &s->life, &best);
    }
    return best;
}

/* ---- interface configuration ---- */

/* The address, or the way to the outside, has just changed. */
void n2n_config_changed(struct n2net *n)
{
    n2n_arp_flush(n);
    n2n_frag_flush(n);
    if (n->ifc.ip) n2n_arp_announce(n);
    n2n_tcp_address_change(n);
    n2n_wake(n, NULL);
}

void n2net_set_static(struct n2net *n, uint32_t ip, uint32_t mask, uint32_t gateway, uint32_t dns)
{
    n2n_enter(n);
    memset(&n->dhcp, 0, sizeof n->dhcp);
    n->ifc.ip = ip;
    n->ifc.mask = mask;
    n->ifc.gateway = gateway;
    n->ifc.dns = dns;
    n->ifc.lease_s = 0;
    n->ifc.state = ip ? N2NET_UP : N2NET_DOWN;
    n2n_config_changed(n);
    n2n_leave(n);
}

void n2net_get_ifinfo(const struct n2net *n, struct n2net_ifinfo *i) { *i = n->ifc; }
const struct n2net_stats *n2net_get_stats(const struct n2net *n) { return &n->st; }
