/* Packet fuzzer: fuzz SEED FRAMES. Two stacks talk to each other while random,
 * damaged and forged frames go into both, and random calls go into the socket
 * interface. ASan and UBSan judge memory; check() judges the TCP invariants.
 * Every frame is reproducible from the seed. */
#include "sim.h"
#include <string.h>

#define KEEP 128
#define NSOCK 24
static struct { uint8_t d[1514]; uint32_t len; int to; } seen[KEEP];
static uint32_t nseen;
static struct { struct n2net_sock *s; int host; } socks[NSOCK];

static void bad(const char *what, const struct n2net_sock *t)
{
    printf("not ok fuzz: %s (state %d)\n", what, t->state);
    abort();
}

static void check(const struct n2net *n)
{
    const struct n2net_sock *t;
    uint32_t i, adv;
    for (t = n->socks; t; t = t->next) {
        if (t->dead) bad("dead socket left in the list", t);
        if (t->type != N2NET_STREAM || t->state < T_SYN_SENT) continue;
        if ((int32_t)(t->snd_nxt - t->snd_una) < 0 || (int32_t)(t->snd_max - t->snd_nxt) < 0) bad("send order", t);
        if (t->state >= T_ESTABLISHED && t->snd_max - t->snd_una > t->snd.len + 1) bad("sent more than there is", t);
        if (t->snd.len > t->snd.cap || t->rcv.len > t->rcv.cap) bad("ring length", t);
        if (t->state != T_SYN_SENT) {
            adv = t->rcv_adv - t->rcv_nxt;
            if ((int32_t)adv > 0 && t->rcv.len + adv > n->cfg.tcp_rcvbuf) bad("window larger than the buffer", t);
        }
        if (t->cwnd == 0 && t->state >= T_ESTABLISHED) bad("cwnd", t);
        for (i = 0; i < t->nooo; i++) {
            if ((int32_t)(t->ooo[i].to - t->ooo[i].from) <= 0) bad("empty range", t);
            if ((int32_t)(t->ooo[i].from - t->rcv_nxt) <= 0) bad("range not ahead", t);
            if (i && (int32_t)(t->ooo[i].from - t->ooo[i - 1].to) <= 0) bad("ranges not apart", t);
            if ((int32_t)(t->rcv_adv - t->ooo[i].to) < 0) bad("range outside the window", t);
        }
        /* nothing may wait without a timer */
        if (t->state >= T_ESTABLISHED && t->state != T_TIME_WAIT && t->snd_max != t->snd_una && !t->rexmt.on)
            bad("unacknowledged data without a timer", t);
    }
}

static void fix(uint8_t *f, uint32_t len)
{
    uint32_t hl, total, l4;
    uint8_t *ip = f + 14, *p;
    if (len < 34 || get16(f + 12) != ETYPE_IP) return;
    hl = (ip[0] & 15u) * 4;
    if (hl < 20 || hl > len - 14) return;
    put16(ip + 10, 0);
    put16(ip + 10, n2n_fold(n2n_sum(0, ip, hl)));
    total = get16(ip + 2);
    if (total < hl || total > len - 14) return;
    l4 = total - hl;
    p = ip + hl;
    if (ip[9] == PROTO_ICMP && l4 >= 4) {
        put16(p + 2, 0);
        put16(p + 2, n2n_fold(n2n_sum(0, p, l4)));
    } else if (ip[9] == PROTO_TCP && l4 >= 20) {
        put16(p + 16, 0);
        put16(p + 16, n2n_fold(n2n_sum(n2n_pseudo(get32(ip + 12), get32(ip + 16), PROTO_TCP, l4), p, l4)));
    } else if (ip[9] == PROTO_UDP && l4 >= 8) {
        put16(p + 6, 0);
        put16(p + 6, n2n_fold(n2n_sum(n2n_pseudo(get32(ip + 12), get32(ip + 16), PROTO_UDP, l4), p, l4)));
    }
}

/* A forged reply from the DNS or DHCP server (host B's address): half-valid contents. */
static uint32_t forge_udp(struct sim *s, uint8_t *f)
{
    struct n2net *n = s->h[0].n;
    uint32_t len = rnd(s) % 400, i, dns = rnd(s) % 2;
    uint8_t *m = f + 42;

    memcpy(f, n->ifc.mac, 6);
    memcpy(f + 6, "\2\0\0\0\0\2", 6);
    put16(f + 12, ETYPE_IP);
    memset(f + 14, 0, 20);
    f[14] = 0x45;
    put16(f + 16, 28 + len);
    f[23] = PROTO_UDP;
    put32(f + 26, IP_B);
    put32(f + 30, IP_A);
    put16(f + 34, dns ? 53 : 67);
    put16(f + 36, dns ? n->dns[0].port : 68);
    put16(f + 38, 8 + len);
    for (i = 0; i < len; i++) m[i] = (uint8_t)(rnd(s) % 3 ? rnd(s) % 8 : rnd(s));
    if (dns && len > 12 + n->dns[0].qlen + 4) {
        put16(m, n->dns[0].id);
        m[2] = 0x81;
        m[3] = (uint8_t)(rnd(s) % 8 ? 0x80 : rnd(s));
        put16(m + 4, 1);
        put16(m + 6, rnd(s) % 5);
        memcpy(m + 12, n->dns[0].qname, n->dns[0].qlen);
        put16(m + 12 + n->dns[0].qlen, 1);
        put16(m + 14 + n->dns[0].qlen, 1);
        for (i = 16 + n->dns[0].qlen; i + 16 < len; i += 1 + rnd(s) % 30) {
            put16(m + i, 0xc000 | (rnd(s) % 2 ? 12 : rnd(s) % len));
            put16(m + i + 2, rnd(s) % 2 ? 1 : 5);
            put16(m + i + 4, 1);
            put16(m + i + 10, rnd(s) % 8);
        }
    }
    if (!dns && len > 240) {
        m[0] = 2;
        put32(m + 4, n->dhcp.xid);
        memcpy(m + 28, n->ifc.mac, 6);
        put32(m + 236, 0x63825363u);
        for (i = 240; i + 8 < len; i += 6) {
            static const uint8_t codes[] = { 53, 54, 51, 1, 3, 6, 58, 59, 0, 255 };
            m[i] = codes[rnd(s) % 10];
            m[i + 1] = (uint8_t)(rnd(s) % 8 ? 4 : rnd(s));
            if (m[i] == 53) {
                m[i + 1] = 4;
                m[i + 2] = (uint8_t)(rnd(s) % 8);
            }
        }
    }
    return 42 + len;
}

static void one_frame(struct sim *s)
{
    uint8_t f[1600];
    uint32_t len, i, k = rnd(s) % 100, edits;
    int to = (int)(rnd(s) % 2);

    if (k < 3 || !nseen) {                      /* noise */
        len = rnd(s) % 1520;
        for (i = 0; i < len; i++) f[i] = (uint8_t)rnd(s);
        if (len >= 14 && rnd(s) % 2) {
            memcpy(f, s->h[to].n->ifc.mac, 6);
            put16(f + 12, rnd(s) % 2 ? ETYPE_IP : ETYPE_ARP);
        }
    } else if (k < 15) {
        len = forge_udp(s, f);
        to = 0;
        fix(f, len);
    } else {                                    /* real traffic, damaged */
        uint32_t from = rnd(s) % min32(nseen, KEEP);
        len = seen[from].len;
        to = seen[from].to;
        memcpy(f, seen[from].d, len);
        edits = rnd(s) % 6;
        for (i = 0; i < edits; i++) {
            uint32_t at = rnd(s) % 3 ? 14 + rnd(s) % 60 : rnd(s) % len;
            if (at >= len) continue;
            switch (rnd(s) % 5) {
            case 0: f[at] ^= (uint8_t)(1u << rnd(s) % 8); break;
            case 1: f[at] = (uint8_t)rnd(s); break;
            case 2: f[at] = rnd(s) % 2 ? 0xff : 0; break;
            case 3:                             /* move sequence or ACK numbers a little */
                if (len >= 54) {
                    at = rnd(s) % 2 ? 38 : 42;
                    put32(f + at, get32(f + at) + rnd(s) % 4096 - 2048);
                }
                break;
            default:                            /* flags, window, header length */
                if (len >= 54) f[46 + rnd(s) % 4] = (uint8_t)rnd(s);
            }
        }
        if (rnd(s) % 8 == 0) len = rnd(s) % (len + 1);
        if (rnd(s) % 8 == 0 && len >= 34) put16(f + 16, len - 14);
        if (rnd(s) % 8) fix(f, len);
    }
    sim_deliver(s, to, f, len);
}

static void one_call(struct sim *s)
{
    static uint8_t b[5000];
    uint32_t i = rnd(s) % NSOCK, ip;
    uint16_t port;
    int host = (int)(rnd(s) % 2), v;
    struct n2net *n = s->h[host].n;
    struct n2net_sock *t = socks[i].s;

    if (!t) {
        if (n2net_open(n, rnd(s) % 4 ? N2NET_STREAM : N2NET_DGRAM, &socks[i].s) < 0) {
            socks[i].s = NULL;
            return;
        }
        socks[i].host = host;
        t = socks[i].s;
        n2net_setopt(t, N2NET_SOL_SOCKET, N2NET_SO_REUSEADDR, 1);
        n2net_setopt(t, N2NET_IPPROTO_TCP, N2NET_TCP_NODELAY, (int)(rnd(s) % 2));
        if (rnd(s) % 2) {
            n2net_bind(t, 0, (uint16_t)(1 + rnd(s) % 5));
            n2net_listen(t, (int)(rnd(s) % 6));
        } else {
            n2net_connect(t, rnd(s) % 8 ? (host ? IP_A : IP_B) : N2NET_LOOPBACK, (uint16_t)(1 + rnd(s) % 5));
        }
        return;
    }
    host = socks[i].host;
    switch (rnd(s) % 14) {
    case 0: case 1: case 2: n2net_send(t, b, rnd(s) % sizeof b); break;
    case 3: case 4: case 5: n2net_recvfrom(t, b, rnd(s) % sizeof b, &ip, &port); break;
    case 6: n2net_connect(t, host ? IP_A : IP_B, (uint16_t)(1 + rnd(s) % 5)); break;
    case 7: case 8:
        i = rnd(s) % NSOCK;
        if (!socks[i].s && n2net_accept(t, &socks[i].s, &ip, &port) == 0) socks[i].host = host;
        break;
    case 9: n2net_shutdown(t, (int)(rnd(s) % 3)); break;
    case 10: n2net_getopt(t, N2NET_SOL_SOCKET, N2NET_SO_ERROR, &v); break;
    case 11: n2net_pollbits(t); break;
    case 12: n2net_sendto(t, b, rnd(s) % 1600, host ? IP_A : IP_B, (uint16_t)(1 + rnd(s) % 5)); break;
    default:
        n2net_close(t);
        socks[i].s = NULL;
    }
}

int main(int argc, char **argv)
{
    uint64_t seed = argc > 1 ? strtoull(argv[1], NULL, 0) : 1;
    uint32_t total = argc > 2 ? (uint32_t)atoi(argv[2]) : 100000, done = 0, round = 0;
    uint32_t good = 0, dropped = 0;

    test_name = "fuzz";
    while (done < total) {
        struct sim s;
        struct link_cfg l = { 0 };
        uint32_t i;
        struct frame *f;
        l.loss = 20;
        l.reorder = 100;
        l.jitter_ms = 20;
        l.delay_ms = 2;
        sim_two(&s, seed * 1000003 + round++, &l, NULL);
        s.h[0].n->ifc.dns = IP_B;
        nseen = 0;
        memset(socks, 0, sizeof socks);
        s.h[0].alloc_fail = s.h[1].alloc_fail = round % 4 == 0 ? 50 : 0;
        for (i = 0; i < 5000 && done < total; i++, done++) {
            uint32_t k;
            for (k = rnd(&s) % 4; k; k--) one_call(&s);
            for (f = s.q; f; f = f->next) {     /* learn what real frames look like */
                if (f->serial < nseen || rnd(&s) % 4) continue;
                k = nseen++ % KEEP;
                memcpy(seen[k].d, f->data, f->len);
                seen[k].len = f->len;
                seen[k].to = f->to;
            }
            one_frame(&s);
            if (rnd(&s) % 400 == 0) n2net_dns_cancel(s.h[0].n, 0), n2net_dns_start(s.h[0].n, "www.example.org");
            if (rnd(&s) % 400 == 0) n2net_ping_cancel(s.h[0].n, 0), n2net_ping_start(s.h[0].n, IP_B, 100, 1000);
            if (rnd(&s) % 1000 == 0) n2net_dhcp_start(s.h[0].n);
            if (rnd(&s) % 200 == 0) n2net_set_static(s.h[0].n, IP_A, 0xffffff00u, IP_B, IP_B);
            sim_step(&s, s.now + 1 + rnd(&s) % (rnd(&s) % 50 ? 20 : 20000));
            check(s.h[0].n);
            check(s.h[1].n);
        }
        s.h[0].alloc_fail = s.h[1].alloc_fail = 0;
        good += n2net_get_stats(s.h[0].n)->tcp_rx + n2net_get_stats(s.h[1].n)->tcp_rx;
        dropped += n2net_get_stats(s.h[0].n)->rx_dropped + n2net_get_stats(s.h[1].n)->rx_dropped;
        /* everything closed: no connection may stay for ever */
        for (i = 0; i < NSOCK; i++)
            if (socks[i].s) n2net_close(socks[i].s);
        sim_run(&s, 3600000);
        EQ(n2net_tcp_count(s.h[0].n), 0);
        EQ(n2net_tcp_count(s.h[1].n), 0);
        sim_free(&s);
    }
    printf("n2net fuzz: seed %lu, %u frames in %u rounds (%u reached TCP, %u dropped), %d failures\n",
           (unsigned long)seed, done, round, good, dropped, failures);
    return failures != 0;
}
