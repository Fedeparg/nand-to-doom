/* ARP (RFC 826) with the timeouts and the packet queue that RFC 1122 2.3.2 asks for. */
#include "n2net_int.h"

#define ARP_LEN 28u
#define ARP_VALID_MS 300000u
#define ARP_RETRY_MS 1000u
#define ARP_TRIES 4

static const uint8_t ones[6] = { 255, 255, 255, 255, 255, 255 };

static void arp_tx(struct n2net *n, uint32_t op, const uint8_t *eth_dst, const uint8_t *tha, uint32_t tpa)
{
    uint8_t f[ETH_HLEN + ARP_LEN];
    memcpy(f, eth_dst, 6);
    memcpy(f + 6, n->ifc.mac, 6);
    put16(f + 12, ETYPE_ARP);
    put16(f + 14, 1);
    put16(f + 16, ETYPE_IP);
    f[18] = 6;
    f[19] = 4;
    put16(f + 20, op);
    memcpy(f + 22, n->ifc.mac, 6);
    put32(f + 28, n->ifc.ip);
    if (tha) memcpy(f + 32, tha, 6);
    else memset(f + 32, 0, 6);
    put32(f + 38, tpa);
    n2n_tx(n, f, sizeof f);
}

/* Gratuitous request: refreshes our entry in everybody's cache. */
void n2n_arp_announce(struct n2net *n) { arp_tx(n, 1, ones, NULL, n->ifc.ip); }

static struct arp_entry *find(struct n2net *n, uint32_t ip)
{
    int i;
    for (i = 0; i < ARP_ENTRIES; i++)
        if (n->arp[i].state != ARP_FREE && n->arp[i].ip == ip) return &n->arp[i];
    return NULL;
}

static void drop(struct n2net *n, struct arp_entry *e)
{
    n2n_free_queue(n, &e->queue);
    memset(e, 0, sizeof *e);
}

static struct arp_entry *new_entry(struct n2net *n, uint32_t ip)
{
    struct arp_entry *best = &n->arp[0];
    int i;
    for (i = 0; i < ARP_ENTRIES; i++) {
        struct arp_entry *e = &n->arp[i];
        if (e->state == ARP_FREE) {
            best = e;
            break;
        }
        if (tdiff(e->used, best->used) < 0) best = e;
    }
    drop(n, best);
    best->ip = ip;
    best->used = ++n->arp_clock;
    return best;
}

void n2n_arp_flush(struct n2net *n)
{
    int i;
    for (i = 0; i < ARP_ENTRIES; i++) drop(n, &n->arp[i]);
}

static void learned(struct n2net *n, struct arp_entry *e, const uint8_t *mac)
{
    struct pkt *q = e->queue;
    e->queue = NULL;
    e->queued = 0;
    e->state = ARP_VALID;
    e->tries = 0;
    memcpy(e->mac, mac, 6);
    n2n_timer(n, &e->timer, ARP_VALID_MS);
    while (q) {
        struct pkt *p = q;
        q = p->next;
        memcpy(pkt_data(p), mac, 6);
        n2n_tx(n, pkt_data(p), p->len);
        n2n_free(n, p);
    }
}

void n2n_arp_input(struct n2net *n, const uint8_t *p, uint32_t len)
{
    uint32_t op, spa, tpa;
    struct arp_entry *e;
    int for_us;

    if (len < ARP_LEN || get16(p) != 1 || get16(p + 2) != ETYPE_IP || p[4] != 6 || p[5] != 4) goto bad;
    op = get16(p + 6);
    spa = get32(p + 14);
    tpa = get32(p + 24);
    if ((op != 1 && op != 2) || (p[8] & 1)) goto bad;
    for_us = n->ifc.ip && tpa == n->ifc.ip;
    if (spa && spa != n->ifc.ip && n->ifc.ip && ((spa ^ n->ifc.ip) & n->ifc.mask) == 0) {
        e = find(n, spa);
        if (!e && for_us && op == 1) e = new_entry(n, spa);  /* it will want an answer to come */
        if (e) learned(n, e, p + 8);
    }
    if (op == 1 && for_us) arp_tx(n, 2, p + 8, p + 8, spa);
    return;
bad:
    n->st.rx_dropped++;
}

int n2n_arp_send(struct n2net *n, uint32_t next_hop, uint8_t *frame, uint32_t len)
{
    struct arp_entry *e = find(n, next_hop);
    struct pkt *p, **pp;

    if (e && e->state == ARP_VALID) {
        e->used = ++n->arp_clock;
        memcpy(frame, e->mac, 6);
        n2n_tx(n, frame, len);
        return 0;
    }
    if (!e) {
        e = new_entry(n, next_hop);
        e->state = ARP_WAIT;
        e->tries = 1;
        arp_tx(n, 1, ones, NULL, next_hop);
        n2n_timer(n, &e->timer, ARP_RETRY_MS);
    }
    e->used = ++n->arp_clock;
    p = n2n_pkt(n, frame, len);
    if (!p) return N2NET_ENOBUFS;
    if (e->queued == ARP_QUEUE) {       /* keep the newest ones */
        struct pkt *old = e->queue;
        e->queue = old->next;
        n2n_free(n, old);
        e->queued--;
    }
    for (pp = &e->queue; *pp; pp = &(*pp)->next) {}
    *pp = p;
    e->queued++;
    return 0;
}

void n2n_arp_timers(struct n2net *n)
{
    int i;
    for (i = 0; i < ARP_ENTRIES; i++) {
        struct arp_entry *e = &n->arp[i];
        uint32_t ip = e->ip;
        if (!n2n_due(n, &e->timer)) continue;
        if (e->state == ARP_WAIT && e->tries < ARP_TRIES) {
            e->tries++;
            arp_tx(n, 1, ones, NULL, ip);
            n2n_timer(n, &e->timer, ARP_RETRY_MS);
        } else {
            int failed = e->state == ARP_WAIT;
            drop(n, e);
            if (failed) n2n_tcp_unreachable(n, ip);
        }
    }
}
