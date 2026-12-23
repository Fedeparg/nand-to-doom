/* UDP (RFC 768). */
#include "n2net_int.h"

#define RXQ_MAX 65536u          /* bytes queued per socket, overhead included; one datagram may exceed it, alone */

static struct n2net_sock *lookup(struct n2net *n, uint32_t lip, uint32_t lport, uint32_t rip, uint32_t rport)
{
    struct n2net_sock *s, *best = NULL;
    int best_score = -1;

    for (s = n->socks; s; s = s->next) {
        int score = 0;
        if (s->type != N2NET_DGRAM || s->dead || !s->bound || s->lport != lport) continue;
        if (s->lip) {
            if (s->lip != lip) continue;
            score++;
        }
        if (s->rip) {
            if (s->rip != rip || s->rport != rport) continue;
            score += 2;
        }
        if (score > best_score) {
            best = s;
            best_score = score;
        }
    }
    return best;
}

void n2n_udp_input(struct n2net *n, uint32_t src, uint32_t dst, const uint8_t *ip,
                   const uint8_t *p, uint32_t len)
{
    uint32_t sport, dport, ulen;
    struct n2net_sock *s;
    struct pkt *k, **pp;

    if (len < UDP_HLEN) goto bad;
    sport = get16(p);
    dport = get16(p + 2);
    ulen = get16(p + 4);
    if (ulen < UDP_HLEN || ulen > len || dport == 0) goto bad;
    if (get16(p + 6) != 0 && n2n_fold(n2n_sum(n2n_pseudo(src, dst, PROTO_UDP, ulen), p, ulen)) != 0) {
        n->st.bad_checksum++;
        goto bad;
    }
    if (dport == 68 && n->dhcp.state != DH_OFF) {
        if (sport == 67) n2n_dhcp_input(n, p + UDP_HLEN, ulen - UDP_HLEN);
        return;
    }
    if (!n2n_is_local(n, dst) && !n2n_is_broadcast(n, dst)) goto bad;
    if (n2n_dns_input(n, src, sport, dport, p + UDP_HLEN, ulen - UDP_HLEN)) return;
    s = lookup(n, dst, dport, src, sport);
    if (!s) {
        n2n_icmp_error(n, 3, 3, ip, get16(ip + 2));
        return;
    }
    if (s->rd_shut || (s->rxq && s->rxq_bytes + ulen + PKT_COST > RXQ_MAX)) goto bad;
    k = n2n_pkt(n, p + UDP_HLEN, ulen - UDP_HLEN);
    if (!k) goto bad;
    k->src_ip = src;
    k->src_port = (uint16_t)sport;
    for (pp = &s->rxq; *pp; pp = &(*pp)->next) {}
    *pp = k;
    s->rxq_bytes += k->len + PKT_COST;
    n2n_wake(n, s);
    return;
bad:
    n->st.rx_dropped++;
}

int n2n_udp_send(struct n2net *n, uint32_t src, uint32_t sport, uint32_t dst, uint32_t dport,
                 const uint8_t *data, uint32_t len)
{
    uint8_t *p = n->txbuf + L4_OFF;
    uint32_t sum;

    if (len > UDP_MAX) return N2NET_EMSGSIZE;
    if (len && data != p + UDP_HLEN) memcpy(p + UDP_HLEN, data, len);
    len += UDP_HLEN;
    put16(p, sport);
    put16(p + 2, dport);
    put16(p + 4, len);
    put16(p + 6, 0);
    sum = n2n_fold(n2n_sum(n2n_pseudo(src, dst, PROTO_UDP, len), p, len));
    put16(p + 6, sum ? sum : 0xffff);
    return n2n_ip_output(n, src, dst, PROTO_UDP, len);
}

/* An ICMP error about something we sent: only connected sockets hear about it. */
void n2n_udp_error(struct n2net *n, uint32_t lip, uint32_t lport, uint32_t rip, uint32_t rport, int err)
{
    struct n2net_sock *s = lookup(n, lip, lport, rip, rport);
    if (!s || !s->rip) return;
    s->error = err;
    n2n_wake(n, s);
}
