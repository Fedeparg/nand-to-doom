/* Host tests of n2net.
 *   test              everything, with fixed seeds
 *   test quick        the same with smaller transfers
 *   test random SEED COUNT    randomised transfers and closes over random links
 *   test bench [SEEDS]        a table of transfer times against loss and round trip; judges nothing
 * Prints "not ok" lines for failures; exit status 0 = none. */
#include "sim.h"
#include <string.h>

static int quick;

/* ================================================================ applications */

struct app {
    struct n2net_sock *s;
    uint32_t tx_total, tx, rx, rx_total;
    uint32_t key_tx, key_rx;
    int shut_after_tx;          /* half-close when everything is sent */
    int fin_sent, eof, closed, bad, err;
};

/* Keys next to each other give unrelated bytes. */
static uint8_t pattern(uint32_t key, uint32_t pos) { return (uint8_t)((pos * 2654435761u + key * 0x2545f491u) >> 23); }

/* Move data; returns 1 if anything happened. */
static int app_pump(struct sim *sim, struct app *a)
{
    static uint8_t b[70000];
    int r, any = 0;
    uint32_t i, want;

    if (!a->s || a->closed) return 0;
    while (a->tx < a->tx_total) {
        want = min32(1 + rnd(sim) % 9000, a->tx_total - a->tx);
        for (i = 0; i < want; i++) b[i] = pattern(a->key_tx, a->tx + i);
        r = n2net_send(a->s, b, want);
        if (r == N2NET_EAGAIN || r == N2NET_ENOBUFS) break;
        if (r <= 0) {
            a->err = r;
            return any;
        }
        a->tx += (uint32_t)r;
        any = 1;
    }
    if (a->tx == a->tx_total && a->shut_after_tx && !a->fin_sent) {
        a->fin_sent = 1;
        any = 1;
        r = n2net_shutdown(a->s, N2NET_SHUT_WR);
        if (r < 0) a->err = r;
    }
    while (!a->eof) {
        r = n2net_recvfrom(a->s, b, 1 + rnd(sim) % 20000, NULL, NULL);
        if (r == N2NET_EAGAIN) break;
        if (r < 0) {
            a->err = r;
            return any;
        }
        any = 1;
        if (r == 0) a->eof = 1;
        for (i = 0; i < (uint32_t)r; i++) a->bad |= b[i] != pattern(a->key_rx, a->rx + i);
        a->rx += (uint32_t)r;
    }
    return any;
}

static int half_open;          /* times that make_pair ended with only the client connected */

/* A connected pair: a on host 0 (client), b on host 1 (server). */
static int make_pair(struct sim *s, uint16_t port, struct n2net_sock **a, struct n2net_sock **b, uint32_t limit)
{
    int tries = 0;
    struct n2net_sock *l;
    uint32_t end = s->now + limit;
    int ra = N2NET_EAGAIN, rb = N2NET_EAGAIN;

    *a = *b = NULL;
    if (n2net_open(s->h[1].n, N2NET_STREAM, &l) < 0) return 0;
    n2net_setopt(l, N2NET_SOL_SOCKET, N2NET_SO_REUSEADDR, 1);
    EQ(n2net_bind(l, 0, port), 0);
    EQ(n2net_listen(l, 4), 0);
    EQ(n2net_open(s->h[0].n, N2NET_STREAM, a), 0);
    do {
        if (ra == N2NET_EAGAIN) ra = n2net_connect(*a, IP_B, port);
        /* four ARP requests in a row can get lost: try again, as people do */
        if (ra == N2NET_EHOSTUNREACH && s->link.loss && tries++ < 5) ra = n2net_connect(*a, IP_B, port);
        if (rb == N2NET_EAGAIN) rb = n2net_accept(l, b, NULL, NULL);
        if (ra != N2NET_EAGAIN && rb != N2NET_EAGAIN) break;
    } while (sim_step(s, end));
    n2net_close(l);
    if (ra != 0 || rb != 0) {
        printf("  connect %d, accept %d\n", ra, rb);
        if (ra == 0 && rb == N2NET_EAGAIN) half_open++;
        if (*a) n2net_close(*a);
        if (!rb) n2net_close(*b);
        return 0;
    }
    return 1;
}

static uint32_t took;           /* the last transfer(), from the SYN to both ends of file, ms */
static uint64_t *trace;         /* for sim.trace of the next ones */
static int silent;

static int transfer(uint64_t seed, const struct link_cfg *l, const struct n2net_config *c,
                    uint32_t ab, uint32_t ba, unsigned alloc_fail, struct n2net_stats *st)
{
    struct sim s;
    struct app a, b;
    uint32_t start, end;
    int ok = 0, was, up;

    sim_two(&s, seed, l, c);
    s.trace = trace;
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    start = s.now;
    was = half_open;
    up = make_pair(&s, 5001, &a.s, &b.s, 600000);
    /* The server gives up when seven SYN-ACKs, or the client's answers to them, get lost
     * in a row: correct, and about 1 in 2000 at the worst rates. Only then, one more try. */
    if (!up && l->loss && half_open != was) {
        printf("  seed %lu: half open, trying again\n", (unsigned long)seed);
        up = make_pair(&s, 5002, &a.s, &b.s, 600000);
    }
    if (up) {
        s.h[0].alloc_fail = s.h[1].alloc_fail = alloc_fail;
        a.tx_total = b.rx_total = ab;
        b.tx_total = a.rx_total = ba;
        a.key_tx = b.key_rx = rnd(&s);
        b.key_tx = a.key_rx = rnd(&s);
        a.shut_after_tx = b.shut_after_tx = 1;
        end = s.now + 1800000000u;
        do {
            while (app_pump(&s, &a) | app_pump(&s, &b)) {}
        } while (!(a.eof && b.eof) && !a.err && !b.err && sim_step(&s, end));
        took = s.now - start;
        s.h[0].alloc_fail = s.h[1].alloc_fail = 0;
        ok = a.eof && b.eof && !a.err && !b.err && !a.bad && !b.bad && a.rx == ba && b.rx == ab;
        if (!ok)
            printf("  seed %lu: a rx %u/%u eof %d err %d bad %d st %d; b rx %u/%u eof %d err %d bad %d st %d\n",
                   (unsigned long)seed, a.rx, ba, a.eof, a.err, a.bad, n2net_tcp_state(a.s), b.rx, ab, b.eof,
                   b.err, b.bad, n2net_tcp_state(b.s));
        n2net_close(a.s);
        n2net_close(b.s);
        sim_run(&s, 1500000);
        EQ(n2net_tcp_count(s.h[0].n), 0);
        EQ(n2net_tcp_count(s.h[1].n), 0);
    } else {
        printf("  seed %lu: no connection\n", (unsigned long)seed);
    }
    if (st) *st = *n2net_get_stats(s.h[0].n);
    if (st && ok && !silent)
        printf("  loss %4.1f%% dup %4.1f%% reorder %4.1f%% corrupt %4.1f%%: %8u + %8u bytes in %7.1f s of simulated time,"
               " %u retransmits (%u fast), %u timeouts\n",
               l->loss / 10.0, l->dup / 10.0, l->reorder / 10.0, l->corrupt / 10.0, ab, ba, (s.now - start - 1500000) / 1000.0,
               st->tcp_retransmits, st->tcp_fast_retransmits, st->tcp_timeouts);
    sim_free(&s);
    return ok;
}

/* ================================================================ bulk */

static void t_bulk(void)
{
    static const unsigned loss[] = { 0, 1, 10, 30, 50, 100, 200 };
    struct n2net_stats st;
    unsigned i;
    for (i = 0; i < sizeof loss / sizeof *loss; i++) {
        uint32_t size = quick ? 1u << 20 : 4u << 20;
        struct link_cfg l = { 0 };
        l.loss = loss[i];
        l.delay_ms = 5;
        CHECK(transfer(100 + i, &l, NULL, size, size, 0, &st));
        if (!loss[i]) EQ(st.tcp_retransmits, 0);
        l.dup = 50;
        l.reorder = 200;
        l.jitter_ms = 30;
        l.corrupt = loss[i] / 2;
        CHECK(transfer(200 + i, &l, NULL, size / 2, size / 2, 0, &st));
    }
}

static void t_bulk_one_way(void)
{
    struct link_cfg l = { 0 };
    struct n2net_stats st;
    l.delay_ms = 20;
    CHECK(transfer(1, &l, NULL, 8u << 20, 0, 0, &st));
    CHECK(transfer(2, &l, NULL, 0, 8u << 20, 0, &st));
    l.kbps = 10000;             /* a bottleneck with a short queue: real congestion */
    l.queue = 12;
    CHECK(transfer(3, &l, NULL, 4u << 20, 0, 0, &st));
    CHECK(st.tcp_fast_retransmits > 0);
    CHECK(transfer(4, &l, NULL, 2u << 20, 2u << 20, 0, &st));
}

static void t_bulk_configs(void)
{
    struct link_cfg l = { 0 };
    struct n2net_config c;
    struct n2net_stats st;
    int i;
    l.loss = 20;
    l.delay_ms = 10;
    l.jitter_ms = 40;
    l.reorder = 50;
    for (i = 0; i < 4; i++) {
        n2net_default_config(&c);
        if (i == 0) c.tcp_rcvbuf = 2048;
        if (i == 1) c.tcp_sndbuf = 2048;
        if (i == 2) c.tcp_rcvbuf = c.tcp_sndbuf = 65535;
        if (i == 3) c.tcp_delack_ms = 0;
        CHECK(transfer(300 + (unsigned)i, &l, &c, 500000, 300000, 0, &st));
    }
}

static void t_bulk_no_memory(void)
{
    struct link_cfg l = { 0 };
    struct n2net_stats st;
    l.delay_ms = 5;
    l.loss = 10;
    CHECK(transfer(7, &l, NULL, 500000, 500000, 200, &st));
}

/* ================================================================ closing */

/* Every way for two applications to end a connection, in both orders. */
enum { C_CLOSE, C_SHUT_CLOSE, C_WAIT_EOF, C_KINDS };

static void prime_arp(struct sim *s)
{
    int id = n2net_ping_start(s->h[0].n, IP_B, 0, 5000);
    sim_run(s, 5001);
    EQ(n2net_ping_result(s->h[0].n, id, NULL), 0);
}

static int end_app(struct app *a, int kind)
{
    static uint8_t b[4096];
    int r;
    if (a->closed) return 0;
    if (kind == C_CLOSE) {
        n2net_close(a->s);
        a->closed = 1;
        return 1;
    }
    if (kind == C_SHUT_CLOSE && !a->fin_sent) {
        a->fin_sent = 1;
        if (n2net_shutdown(a->s, N2NET_SHUT_WR) < 0) a->err = 1;
    }
    while ((r = n2net_recvfrom(a->s, b, sizeof b, NULL, NULL)) > 0) a->rx += (uint32_t)r;
    if (r == N2NET_EAGAIN) return 0;
    if (r < 0) a->err = r;
    n2net_close(a->s);
    a->closed = 1;
    return 1;
}

static void close_case(uint64_t seed, unsigned loss, int ka, int kb, uint32_t gap_a, uint32_t gap_b, int data)
{
    struct sim s;
    struct app a, b;
    struct link_cfg l = { 0 };
    uint32_t t0, i;
    char msg[600];

    l.loss = loss;
    l.reorder = loss;
    l.dup = loss;
    l.jitter_ms = 25;
    l.delay_ms = 10;
    sim_two(&s, seed, &l, NULL);
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    memset(msg, 'x', sizeof msg);
    if (!make_pair(&s, 80, &a.s, &b.s, 600000)) {
        CHECK(loss >= 200);     /* seven SYNs can get lost, though hardly below this */
        sim_run(&s, 600000);
        sim_free(&s);
        return;
    }
    if (data) {
        EQ(n2net_send(a.s, msg, sizeof msg), sizeof msg);
        EQ(n2net_send(b.s, msg, 100), 100);
    }
    t0 = s.now;
    for (i = 0; i < 1500000 && !(a.closed && b.closed && n2net_tcp_count(s.h[0].n) + n2net_tcp_count(s.h[1].n) == 0);) {
        uint32_t left;
        if (s.now - t0 >= gap_a) end_app(&a, ka);
        if (s.now - t0 >= gap_b) end_app(&b, kb);
        left = s.now + 10;
        while (sim_step(&s, left)) {}
        i += 10;
        /* A single RST that gets lost leaves the other side half-open. TCP only
         * finds out by sending something; an application that has already sent its
         * FIN needs a timeout of its own. */
        if (loss && data && i % 100000 == 0) {
            if (!a.closed && kb == C_CLOSE && n2net_send(a.s, "?", 1) == N2NET_EPIPE) end_app(&a, C_CLOSE);
            if (!b.closed && ka == C_CLOSE && n2net_send(b.s, "?", 1) == N2NET_EPIPE) end_app(&b, C_CLOSE);
        }
    }
    if (!a.closed || !b.closed)
        printf("  close case seed %lu loss %u kinds %d %d gaps %u %u data %d: states %d %d\n", (unsigned long)seed, loss,
               ka, kb, gap_a, gap_b, data, a.closed ? -1 : n2net_tcp_state(a.s), b.closed ? -1 : n2net_tcp_state(b.s));
    CHECK(a.closed && b.closed);
    EQ(n2net_tcp_count(s.h[0].n), 0);
    EQ(n2net_tcp_count(s.h[1].n), 0);
    if (ka != C_CLOSE && kb != C_CLOSE && data) {        /* nobody aborted: nothing may be lost */
        EQ(a.err, 0);
        EQ(b.err, 0);
        EQ(a.rx, 100);
        EQ(b.rx, sizeof msg);
    }
    sim_free(&s);
}

static void t_close_orders(void)
{
    static const uint32_t gaps[] = { 0, 5, 15, 300 };
    static const unsigned loss[] = { 0, 50, 200 };
    unsigned i, j, k, ka, kb, d, seed = 0;
    for (i = 0; i < 3; i++)
        for (j = 0; j < 4; j++)
            for (k = 0; k < 4; k++)
                for (ka = 0; ka < C_KINDS; ka++)
                    for (kb = 0; kb < C_KINDS; kb++)
                        for (d = 0; d < 2; d++) {
                            if (ka == C_WAIT_EOF && kb == C_WAIT_EOF) continue; /* nobody would start */
                            close_case(1000 + seed++, loss[i], (int)ka, (int)kb, gaps[j], gaps[k], (int)d);
                        }
}

/* ================================================================ socket semantics */

static void t_refused_and_errors(void)
{
    struct sim s;
    struct n2net_sock *a, *u, *b;
    struct n2net_ifinfo inf;
    uint8_t buf[2000];
    uint32_t ip;
    uint16_t port;
    int v;

    memset(buf, 0, sizeof buf);
    sim_two(&s, 1, NULL, NULL);
    EQ(n2net_open(s.h[0].n, 3, &a), N2NET_EINVAL);
    EQ(n2net_open(s.h[0].n, N2NET_STREAM, &a), 0);
    EQ(n2net_send(a, buf, 1), N2NET_ENOTCONN);
    EQ(n2net_recvfrom(a, buf, 1, NULL, NULL), N2NET_ENOTCONN);
    EQ(n2net_shutdown(a, N2NET_SHUT_WR), N2NET_ENOTCONN);
    EQ(n2net_getpeername(a, &ip, &port), N2NET_ENOTCONN);
    EQ(n2net_connect(a, IP_B, 9), N2NET_EAGAIN);
    EQ(n2net_send(a, buf, 1), N2NET_EAGAIN);
    EQ(n2net_pollbits(a), 0);
    sim_run(&s, 100);
    CHECK(n2net_pollbits(a) & N2NET_POLLERR);
    EQ(n2net_connect(a, IP_B, 9), N2NET_ECONNREFUSED);
    /* the same socket may try again; this time the error comes through SO_ERROR */
    EQ(n2net_connect(a, IP_B, 9), N2NET_EAGAIN);
    sim_run(&s, 100);
    EQ(n2net_getopt(a, N2NET_SOL_SOCKET, N2NET_SO_ERROR, &v), 0);
    EQ(v, 111);
    EQ(n2net_getopt(a, N2NET_SOL_SOCKET, N2NET_SO_ERROR, &v), 0);
    EQ(v, 0);
    /* nobody there: ARP gives up; not on our network and no gateway; no such port */
    EQ(n2net_connect(a, N2NET_IP(10, 0, 0, 77), 9), N2NET_EAGAIN);
    sim_run(&s, 10000);
    EQ(n2net_connect(a, N2NET_IP(10, 0, 0, 77), 9), N2NET_EHOSTUNREACH);
    EQ(n2net_connect(a, N2NET_IP(8, 8, 8, 8), 9), N2NET_ENETUNREACH);
    EQ(n2net_connect(a, IP_A | 255, 9), N2NET_ENETUNREACH);
    EQ(n2net_bind(a, IP_B, 1), N2NET_EINVAL);           /* already bound by connect */
    EQ(n2net_setopt(a, 77, 1, 1), N2NET_ENOPROTOOPT);
    n2net_close(a);

    EQ(n2net_open(s.h[0].n, N2NET_DGRAM, &u), 0);
    EQ(n2net_listen(u, 1), N2NET_EOPNOTSUPP);
    EQ(n2net_send(u, buf, 1), N2NET_EDESTADDRREQ);
    EQ(n2net_bind(u, IP_B, 5), N2NET_EADDRNOTAVAIL);
    EQ(n2net_bind(u, 0, 5), 0);
    EQ(n2net_open(s.h[0].n, N2NET_DGRAM, &b), 0);
    EQ(n2net_bind(b, IP_A, 5), N2NET_EADDRINUSE);
    EQ(n2net_bind(b, IP_A, 6), 0);
    n2net_close(b);
    EQ(n2net_sendto(u, buf, 1473, IP_B, 7), N2NET_EMSGSIZE);
    EQ(n2net_sendto(u, buf, 1472, IP_B, 7), 1472);
    sim_run(&s, 100);
    EQ(n2net_recvfrom(u, buf, 1, NULL, NULL), N2NET_EAGAIN);    /* not connected: no ICMP errors */
    EQ(n2net_connect(u, IP_B, 7), 0);
    EQ(n2net_send(u, buf, 3), 3);
    sim_run(&s, 100);
    EQ(n2net_recvfrom(u, buf, 1, NULL, NULL), N2NET_ECONNREFUSED);
    EQ(n2net_recvfrom(u, buf, 1, NULL, NULL), N2NET_EAGAIN);
    n2net_close(u);
    n2net_get_ifinfo(s.h[0].n, &inf);
    EQ(inf.state, N2NET_UP);
    sim_free(&s);
}

static void t_listen_accept(void)
{
    struct sim s;
    struct n2net_sock *l, *l2, *c[6], *k[6];
    uint32_t ip;
    uint16_t port, p2;
    int i, up = 0;

    sim_two(&s, 1, NULL, NULL);
    EQ(n2net_open(s.h[1].n, N2NET_STREAM, &l), 0);
    EQ(n2net_accept(l, &k[0], NULL, NULL), N2NET_EINVAL);
    EQ(n2net_bind(l, 0, 80), 0);
    EQ(n2net_listen(l, 3), 0);
    EQ(n2net_connect(l, IP_A, 1), N2NET_EOPNOTSUPP);
    EQ(n2net_accept(l, &k[0], NULL, NULL), N2NET_EAGAIN);
    EQ(n2net_open(s.h[1].n, N2NET_STREAM, &l2), 0);
    EQ(n2net_bind(l2, IP_B, 80), N2NET_EADDRINUSE);
    n2net_setopt(l2, N2NET_SOL_SOCKET, N2NET_SO_REUSEADDR, 1);
    EQ(n2net_bind(l2, IP_B, 80), N2NET_EADDRINUSE);     /* somebody listens */
    n2net_close(l2);
    prime_arp(&s);
    /* 3 fit in the queue; the others keep trying until there is room */
    for (i = 0; i < 6; i++) {
        EQ(n2net_open(s.h[0].n, N2NET_STREAM, &c[i]), 0);
        EQ(n2net_connect(c[i], IP_B, 80), N2NET_EAGAIN);
    }
    sim_run(&s, 500);
    for (i = 0; i < 6; i++) up += n2net_connect(c[i], IP_B, 80) == 0;
    EQ(up, 3);
    EQ(n2net_pollbits(l), N2NET_POLLIN);
    for (i = 0; i < 3; i++) {
        EQ(n2net_accept(l, &k[i], &ip, &port), 0);
        EQ(ip, IP_A);
        n2net_getsockname(c[i], &ip, &p2);
        EQ(p2, port);
        EQ(ip, IP_A);
        EQ(n2net_getpeername(k[i], &ip, &p2), 0);
        EQ(p2, port);
    }
    EQ(n2net_accept(l, &k[3], NULL, NULL), N2NET_EAGAIN);
    sim_run(&s, 10000);
    EQ(n2net_connect(c[0], IP_B, 80), N2NET_EISCONN);
    for (i = 3; i < 6; i++) {
        EQ(n2net_connect(c[i], IP_B, 80), 0);
        if (i < 5) EQ(n2net_accept(l, &k[i], NULL, NULL), 0);
    }
    /* closing the listener resets the one it still holds, not the accepted ones */
    n2net_close(l);
    sim_run(&s, 100);
    for (i = up = 0; i < 6; i++) {
        if (n2net_recvfrom(c[i], &ip, 1, NULL, NULL) == N2NET_EAGAIN) continue;
        up++;
        EQ(n2net_recvfrom(c[i], &ip, 1, NULL, NULL), 0);
        EQ(n2net_send(c[i], &ip, 1), N2NET_EPIPE);
    }
    EQ(up, 1);
    /* the port is still in use by the accepted ones: only with SO_REUSEADDR */
    EQ(n2net_open(s.h[1].n, N2NET_STREAM, &l), 0);
    EQ(n2net_bind(l, 0, 80), N2NET_EADDRINUSE);
    n2net_setopt(l, N2NET_SOL_SOCKET, N2NET_SO_REUSEADDR, 1);
    EQ(n2net_bind(l, 0, 80), 0);
    EQ(n2net_listen(l, 3), 0);
    n2net_close(l);
    for (i = 0; i < 6; i++) n2net_close(c[i]);
    for (i = 0; i < 5; i++) n2net_close(k[i]);
    sim_run(&s, 200000);
    EQ(n2net_tcp_count(s.h[0].n) + n2net_tcp_count(s.h[1].n), 0);
    sim_free(&s);
}

static void t_eof_epipe_poll(void)
{
    struct sim s;
    struct n2net_sock *a, *b;
    char buf[64];
    sim_two(&s, 5, NULL, NULL);
    CHECK(make_pair(&s, 80, &a, &b, 10000));
    EQ(n2net_pollbits(a), N2NET_POLLOUT);
    EQ(n2net_send(a, "hello", 5), 5);
    EQ(n2net_send(a, "", 0), 0);
    EQ(n2net_shutdown(a, N2NET_SHUT_WR), 0);
    EQ(n2net_send(a, "x", 1), N2NET_EPIPE);
    sim_run(&s, 10);
    EQ(n2net_pollbits(b), N2NET_POLLIN | N2NET_POLLOUT);
    EQ(n2net_recvfrom(b, buf, 2, NULL, NULL), 2);
    EQ(n2net_recvfrom(b, buf, 64, NULL, NULL), 3);
    EQ(n2net_recvfrom(b, buf, 64, NULL, NULL), 0);
    EQ(n2net_recvfrom(b, buf, 64, NULL, NULL), 0);
    CHECK(n2net_pollbits(b) & N2NET_POLLIN);
    /* the other direction still works */
    EQ(n2net_send(b, "bye", 3), 3);
    sim_run(&s, 100);
    EQ(n2net_recvfrom(a, buf, 64, NULL, NULL), 3);
    EQ(n2net_recvfrom(a, buf, 64, NULL, NULL), N2NET_EAGAIN);
    n2net_close(b);
    sim_run(&s, 100);
    EQ(n2net_recvfrom(a, buf, 64, NULL, NULL), 0);
    EQ(n2net_tcp_state(a), T_TIME_WAIT);
    CHECK(n2net_pollbits(a) & N2NET_POLLHUP);
    n2net_close(a);
    sim_run(&s, 31000);
    EQ(n2net_tcp_count(s.h[0].n), 0);

    /* closing with unread data resets, so that the sender knows */
    CHECK(make_pair(&s, 80, &a, &b, 10000));
    EQ(n2net_send(a, "lost", 4), 4);
    sim_run(&s, 100);
    n2net_close(b);
    sim_run(&s, 100);
    EQ(n2net_send(a, "x", 1), N2NET_ECONNRESET);
    EQ(n2net_send(a, "x", 1), N2NET_EPIPE);
    n2net_close(a);
    /* data for a socket that was closed */
    CHECK(make_pair(&s, 80, &a, &b, 10000));
    n2net_close(b);
    sim_run(&s, 100);
    EQ(n2net_send(a, "x", 1), 1);
    sim_run(&s, 100);
    EQ(n2net_recvfrom(a, buf, 1, NULL, NULL), N2NET_ECONNRESET);
    n2net_close(a);
    EQ(n2net_tcp_count(s.h[0].n) + n2net_tcp_count(s.h[1].n), 0);
    sim_free(&s);
}

static void t_zero_window(void)
{
    struct sim s;
    struct link_cfg l = { 0 };
    struct app a, b;
    uint32_t probes;
    int r;

    l.delay_ms = 10;
    l.loss = 100;
    sim_two(&s, 9, &l, NULL);
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    CHECK(make_pair(&s, 80, &a.s, &b.s, 60000));
    a.tx_total = 200000;
    a.key_tx = b.key_rx = 5;
    a.eof = 1;
    a.shut_after_tx = 1;
    /* The reader sleeps for an hour: the sender must keep probing and not give up. */
    do app_pump(&s, &a);
    while (sim_step(&s, s.now + 60000) && a.tx < 65000);
    for (r = 0; r < 360; r++) {
        app_pump(&s, &a);
        sim_run(&s, 10000);
    }
    EQ(a.tx, 65536);
    EQ(n2net_send(a.s, "x", 1), N2NET_EAGAIN);
    EQ(n2net_tcp_state(a.s), T_ESTABLISHED);
    probes = n2net_get_stats(s.h[0].n)->tcp_probes;
    CHECK(probes >= 55 && probes < 90);         /* once a minute after the back-off */
    r = 0;
    while (!b.eof && r++ < 100000) {
        app_pump(&s, &a);
        app_pump(&s, &b);
        if (!sim_step(&s, s.now + 1000000)) break;
    }
    app_pump(&s, &b);
    EQ(b.rx, 200000);
    EQ(b.bad, 0);
    n2net_close(a.s);
    n2net_close(b.s);
    /* An orphan with data for a reader that never reads does not live forever. */
    s.link.loss = 0;
    CHECK(make_pair(&s, 80, &a.s, &b.s, 60000));
    a.tx = a.fin_sent = a.err = 0;
    a.tx_total = 65536;
    do app_pump(&s, &a);
    while (sim_step(&s, s.now + 60000) && a.tx < 65536);
    n2net_close(a.s);
    EQ(n2net_tcp_count(s.h[0].n) > 0, 1);
    sim_run(&s, 3600000);
    EQ(n2net_tcp_count(s.h[0].n), 0);
    n2net_close(b.s);
    sim_free(&s);
}

static void t_dead_peer(void)
{
    struct sim s;
    struct n2net_sock *a, *b;
    uint32_t t;
    char c;
    sim_two(&s, 3, NULL, NULL);
    CHECK(make_pair(&s, 80, &a, &b, 10000));
    s.link.loss = 1000;
    EQ(n2net_send(a, "hello", 5), 5);
    t = s.now;
    while (n2net_tcp_state(a) == T_ESTABLISHED && sim_step(&s, t + 2000000)) {}
    EQ(n2net_recvfrom(a, &c, 1, NULL, NULL), N2NET_ETIMEDOUT);
    CHECK(s.now - t > 100000 && s.now - t < 600000);    /* R2 of RFC 1122: at least 100 s */
    n2net_close(a);
    /* connecting into the void */
    s.link.loss = 0;
    prime_arp(&s);
    s.link.loss = 1000;
    EQ(n2net_open(s.h[0].n, N2NET_STREAM, &a), 0);
    EQ(n2net_connect(a, IP_B, 80), N2NET_EAGAIN);
    t = s.now;
    while (n2net_connect(a, IP_B, 80) == N2NET_EAGAIN && sim_step(&s, t + 2000000)) {}
    CHECK(s.now - t > 60000 && s.now - t < 200000);
    n2net_close(a);
    n2net_close(b);
    sim_run(&s, 1000000);
    sim_free(&s);
}

static void t_time_wait_reuse(void)
{
    struct sim s;
    struct n2net_sock *l, *a, *b;
    int i;
    char c;
    sim_two(&s, 3, NULL, NULL);
    EQ(n2net_open(s.h[1].n, N2NET_STREAM, &l), 0);
    EQ(n2net_bind(l, 0, 80), 0);
    EQ(n2net_listen(l, 5), 0);
    /* The server closes first (TIME_WAIT there) and the client comes back from the
     * same port. A lower initial sequence number has to wait for the timer. */
    for (i = 0; i < 20; i++) {
        EQ(n2net_open(s.h[0].n, N2NET_STREAM, &a), 0);
        n2net_setopt(a, N2NET_SOL_SOCKET, N2NET_SO_REUSEADDR, 1);
        EQ(n2net_bind(a, 0, 4000), 0);
        EQ(n2net_connect(a, IP_B, 80), N2NET_EAGAIN);
        sim_run(&s, 40000);
        EQ(n2net_connect(a, IP_B, 80), 0);
        EQ(n2net_accept(l, &b, NULL, NULL), 0);
        n2net_close(b);
        sim_run(&s, 10);
        EQ(n2net_recvfrom(a, &c, 1, NULL, NULL), 0);
        n2net_close(a);
        sim_run(&s, 10);
        EQ(n2net_tcp_count(s.h[0].n), 0);
        EQ(n2net_tcp_count(s.h[1].n), 1);
    }
    n2net_close(l);
    sim_free(&s);
}

/* A server that closes first keeps every connection for 30 s: that has a limit, and
 * the latest ones stay. */
static void t_time_wait_limit(void)
{
    struct sim s;
    struct n2net_sock *l, *a, *b, *t;
    int i, newest = 0;
    char c;

    sim_two(&s, 3, NULL, NULL);
    EQ(n2net_open(s.h[1].n, N2NET_STREAM, &l), 0);
    EQ(n2net_bind(l, 0, 80), 0);
    EQ(n2net_listen(l, 5), 0);
    for (i = 0; i < 400; i++) {
        EQ(n2net_open(s.h[0].n, N2NET_STREAM, &a), 0);
        EQ(n2net_bind(a, 0, 4000 + (uint32_t)i), 0);
        EQ(n2net_connect(a, IP_B, 80), N2NET_EAGAIN);
        sim_run(&s, 10);
        EQ(n2net_accept(l, &b, NULL, NULL), 0);
        n2net_close(b);
        sim_run(&s, 10);
        EQ(n2net_recvfrom(a, &c, 1, NULL, NULL), 0);
        n2net_close(a);
        sim_run(&s, 10);
    }
    CHECK(n2net_tcp_count(s.h[1].n) >= 100);
    CHECK(n2net_tcp_count(s.h[1].n) <= 256);
    for (t = s.h[1].n->socks; t; t = t->next)
        if (t->rport == 4399) newest = 1;
    CHECK(newest);
    n2net_close(l);
    sim_free(&s);
}

static void t_loopback(void)
{
    struct sim s;
    struct n2net *n;
    struct n2net_sock *l, *a, *b, *u;
    static uint8_t buf[100000], in[100000];
    uint32_t i, tx = 0, rx = 0, ip;
    uint16_t port;
    int r;

    sim_init(&s, 4, NULL);
    sim_host(&s, 0, NULL);      /* no address: 127.0.0.1 works anyway */
    n = s.h[0].n;
    for (i = 0; i < sizeof buf; i++) buf[i] = pattern(1, i);
    EQ(n2net_open(n, N2NET_STREAM, &l), 0);
    EQ(n2net_bind(l, N2NET_LOOPBACK, 80), 0);
    EQ(n2net_listen(l, 1), 0);
    EQ(n2net_open(n, N2NET_STREAM, &a), 0);
    EQ(n2net_connect(a, IP_B, 80), N2NET_ENETUNREACH);
    /* no EAGAIN: the wakeup would have come before the caller could sleep */
    EQ(n2net_connect(a, N2NET_LOOPBACK, 81), N2NET_ECONNREFUSED);
    EQ(n2net_connect(a, N2NET_LOOPBACK, 80), 0);
    EQ(n2net_connect(a, N2NET_LOOPBACK, 80), N2NET_EISCONN);
    EQ(n2net_accept(l, &b, &ip, &port), 0);
    EQ(ip, N2NET_LOOPBACK);
    while (rx < sizeof buf) {
        if (tx < sizeof buf && (r = n2net_send(a, buf + tx, sizeof buf - tx)) > 0) tx += (uint32_t)r;
        while ((r = n2net_recvfrom(b, in + rx, sizeof in - rx, NULL, NULL)) > 0) rx += (uint32_t)r;
        if (!sim_step(&s, s.now + 1000) && r != N2NET_EAGAIN) break;
    }
    CHECK(memcmp(buf, in, sizeof in) == 0);
    n2net_close(a);
    n2net_close(b);
    n2net_close(l);
    /* a socket connected to itself (simultaneous open with itself) */
    EQ(n2net_open(n, N2NET_STREAM, &a), 0);
    EQ(n2net_bind(a, N2NET_LOOPBACK, 5000), 0);
    EQ(n2net_connect(a, N2NET_LOOPBACK, 5000), 0);
    EQ(n2net_send(a, "me", 2), 2);
    sim_run(&s, 1000);
    EQ(n2net_recvfrom(a, in, 9, NULL, NULL), 2);
    n2net_close(a);
    EQ(n2net_open(n, N2NET_DGRAM, &u), 0);
    EQ(n2net_bind(u, 0, 53), 0);
    EQ(n2net_sendto(u, "x", 1, N2NET_LOOPBACK, 53), 1);
    EQ(n2net_recvfrom(u, in, 9, &ip, &port), 1);
    EQ(port, 53);
    n2net_close(u);
    r = n2net_ping_start(n, N2NET_LOOPBACK, 10, 100);
    EQ(n2net_ping_result(n, r, NULL), 0);
    sim_run(&s, 200000);
    EQ(n2net_tcp_count(n), 0);
    sim_free(&s);
}

static void t_udp_ping(void)
{
    struct sim s;
    struct link_cfg l = { 0 };
    struct n2net_sock *u, *v;
    uint8_t buf[1500];
    uint32_t ip, rtt, i;
    uint16_t port;
    int id, id2;

    l.delay_ms = 7;
    sim_two(&s, 1, &l, NULL);
    EQ(n2net_open(s.h[0].n, N2NET_DGRAM, &u), 0);
    EQ(n2net_open(s.h[1].n, N2NET_DGRAM, &v), 0);
    EQ(n2net_bind(v, 0, 7), 0);
    for (i = 0; i < 3; i++) EQ(n2net_sendto(u, "abc", i, IP_B, 7), i);      /* wait together for ARP */
    sim_run(&s, 50);
    CHECK(n2net_pollbits(v) & N2NET_POLLIN);
    for (i = 0; i < 3; i++) EQ(n2net_recvfrom(v, buf, sizeof buf, &ip, &port), i);
    EQ(ip, IP_A);
    EQ(n2net_recvfrom(v, buf, sizeof buf, NULL, NULL), N2NET_EAGAIN);
    memset(buf, 7, sizeof buf);
    EQ(n2net_sendto(v, buf, 1472, ip, port), 1472);
    sim_run(&s, 50);
    memset(buf, 0, sizeof buf);
    EQ(n2net_recvfrom(u, buf, 10, NULL, NULL), 10);             /* cut short */
    EQ(buf[9], 7);
    EQ(n2net_recvfrom(u, buf, 10, NULL, NULL), N2NET_EAGAIN);
    EQ(n2net_sendto(u, "all", 3, BROADCAST, 7), 3);
    EQ(n2net_sendto(u, "all", 3, IP_A | 255, 7), 3);
    sim_run(&s, 50);
    EQ(n2net_recvfrom(v, buf, 10, NULL, NULL), 3);
    EQ(n2net_recvfrom(v, buf, 10, NULL, NULL), 3);
    /* a slow reader loses datagrams, not memory */
    for (i = 0; i < 200; i++) EQ(n2net_sendto(u, buf, 1000, IP_B, 7), 1000);
    sim_run(&s, 50);
    for (i = 0; n2net_recvfrom(v, buf, sizeof buf, NULL, NULL) == 1000; i++) {}
    EQ(i, 65536 / 1064);
    n2net_close(u);
    n2net_close(v);

    id = n2net_ping_start(s.h[0].n, IP_B, 1472, 1000);
    id2 = n2net_ping_start(s.h[0].n, N2NET_IP(10, 0, 0, 9), 0, 1000);
    EQ(n2net_ping_result(s.h[0].n, id, &rtt), N2NET_EAGAIN);
    sim_run(&s, 100);
    EQ(n2net_ping_result(s.h[0].n, id, &rtt), 0);
    EQ(rtt, 14);
    EQ(n2net_ping_result(s.h[0].n, id, &rtt), N2NET_EINVAL);
    EQ(n2net_ping_result(s.h[0].n, id2, &rtt), N2NET_EAGAIN);
    sim_run(&s, 1000);
    EQ(n2net_ping_result(s.h[0].n, id2, &rtt), N2NET_ETIMEDOUT);
    EQ(n2net_ping_start(s.h[0].n, IP_B, 1473, 1), N2NET_EMSGSIZE);
    sim_free(&s);
}

/* ================================================================ a hand-made peer */

struct peer {
    uint8_t f[64][1520];        /* frames from the stack, ARP already answered */
    uint32_t len[64];
    uint32_t n;
    int mute_arp;
};

static void peer_tap(struct sim *s, const uint8_t *f, uint32_t len)
{
    struct peer *p = s->tap_ctx;
    if (get16(f + 12) == ETYPE_ARP) {
        uint8_t r[42];
        if (get16(f + 20) != 1 || p->mute_arp || get32(f + 28) == get32(f + 38)) return;
        memcpy(r, f + 6, 6);
        memcpy(r + 6, "\2\0\0\0\0\2", 6);
        memcpy(r + 12, f + 12, 8);
        put16(r + 20, 2);
        memcpy(r + 22, r + 6, 6);
        memcpy(r + 28, f + 38, 4);
        memcpy(r + 32, f + 22, 10);
        sim_send(s, 1, r, 42);
        return;
    }
    if (p->n < 64) {
        memcpy(p->f[p->n], f, len);
        p->len[p->n++] = len;
    }
}

static uint32_t raw_opts;       /* bytes of IP options (NOPs) in what raw_frag sends */

/* The len bytes at offset off of what the datagram carries; more = not the last ones. */
static void raw_frag(struct sim *s, uint32_t src, uint32_t dst, uint32_t proto, uint32_t id, uint32_t off, int more,
                     const uint8_t *l4, uint32_t len)
{
    uint8_t f[1514];
    uint32_t hl = 20 + raw_opts;
    memcpy(f, src == 0 ? "\377\377\377\377\377\377" : "\2\0\0\0\0\1", 6);
    memcpy(f, "\2\0\0\0\0\1", 6);
    memcpy(f + 6, "\2\0\0\0\0\2", 6);
    put16(f + 12, ETYPE_IP);
    memset(f + 14, 0, 20);
    memset(f + 34, 1, raw_opts);
    f[14] = (uint8_t)(0x40 | hl / 4);
    put16(f + 16, hl + len);
    put16(f + 18, id);
    put16(f + 20, off / 8 | (more ? 0x2000u : 0));
    f[22] = 64;
    f[23] = (uint8_t)proto;
    put32(f + 26, src);
    put32(f + 30, dst);
    put16(f + 24, n2n_fold(n2n_sum(0, f + 14, hl)));
    memcpy(f + 14 + hl, l4, len);
    sim_send(s, 1, f, 14 + hl + len);
}

static void raw_ip(struct sim *s, uint32_t src, uint32_t dst, uint32_t proto, const uint8_t *l4, uint32_t len)
{
    raw_frag(s, src, dst, proto, 0, 0, 0, l4, len);
}

/* One IP datagram of len bytes after the header, from 10.0.0.2 in pieces of at most `piece`
 * bytes (a multiple of 8), in order. */
static void raw_pieces(struct sim *s, uint32_t proto, uint32_t id, const uint8_t *l4, uint32_t len, uint32_t piece)
{
    uint32_t off, c;
    for (off = 0; off < len; off += c) {
        c = min32(piece, len - off);
        raw_frag(s, IP_B, IP_A, proto, id, off, off + c < len, l4 + off, c);
    }
}

#define FIN 1u
#define SYN 2u
#define RST 4u
#define PSH 8u
#define ACKF 16u

static uint32_t raw_sport = 80;

/* From 10.0.0.2:raw_sport to 10.0.0.1:port; returns its length. */
static uint32_t tcp_bytes(uint8_t *t, uint32_t port, uint32_t flags, uint32_t seq, uint32_t ack, uint32_t wnd,
                          const void *data, uint32_t len)
{
    memset(t, 0, 20);
    put16(t, raw_sport);
    put16(t + 2, port);
    put32(t + 4, seq);
    put32(t + 8, ack);
    t[12] = 0x50;
    t[13] = (uint8_t)flags;
    put16(t + 14, wnd);
    if (len) memcpy(t + 20, data, len);
    put16(t + 16, n2n_fold(n2n_sum(n2n_pseudo(IP_B, IP_A, PROTO_TCP, 20 + len), t, 20 + len)));
    return 20 + len;
}

static void raw_tcp(struct sim *s, uint32_t port, uint32_t flags, uint32_t seq, uint32_t ack, uint32_t wnd,
                    const void *data, uint32_t len)
{
    uint8_t t[1480];
    raw_ip(s, IP_B, IP_A, PROTO_TCP, t, tcp_bytes(t, port, flags, seq, ack, wnd, data, len));
}

static uint32_t udp_bytes(uint8_t *t, uint32_t src, uint32_t sport, uint32_t dst, uint32_t dport, const uint8_t *d,
                          uint32_t len)
{
    put16(t, sport);
    put16(t + 2, dport);
    put16(t + 4, 8 + len);
    put16(t + 6, 0);
    memcpy(t + 8, d, len);
    put16(t + 6, n2n_fold(n2n_sum(n2n_pseudo(src, dst, PROTO_UDP, 8 + len), t, 8 + len)));
    return 8 + len;
}

static void raw_udp(struct sim *s, uint32_t src, uint32_t sport, uint32_t dst, uint32_t dport, const uint8_t *d, uint32_t len)
{
    uint8_t t[1480];
    raw_ip(s, src, dst, PROTO_UDP, t, udp_bytes(t, src, sport, dst, dport, d, len));
}

struct tseg { uint32_t flags, seq, ack, wnd, len, sport; const uint8_t *data; };

/* Runs up to ms and takes the next TCP segment the stack sent; 0 = none. */
static int next_seg(struct sim *s, struct tseg *g, uint32_t ms)
{
    struct peer *p = s->tap_ctx;
    static uint8_t f[1520];
    uint32_t end = s->now + ms, hl;
    while (!p->n && sim_step(s, end)) {}
    memset(g, 0, sizeof *g);
    if (!p->n) return 0;
    memcpy(f, p->f[0], sizeof f);
    hl = (uint32_t)(f[34 + 12] >> 4) * 4;
    g->len = p->len[0] - 34 - hl;
    p->n--;
    memmove(p->f[0], p->f[1], p->n * sizeof p->f[0]);
    memmove(&p->len[0], &p->len[1], p->n * sizeof p->len[0]);
    if (f[23] != PROTO_TCP) return 0;
    g->sport = get16(f + 34);
    g->seq = get32(f + 38);
    g->ack = get32(f + 42);
    g->flags = f[47];
    g->wnd = get16(f + 48);
    g->data = f + 34 + hl;
    return 1;
}

static struct peer peer;

static struct n2net_sock *peer_setup(struct sim *s, const struct n2net_config *c)
{
    struct n2net_sock *a;
    memset(&peer, 0, sizeof peer);
    sim_init(s, 77, NULL);
    sim_host(s, 0, c);
    s->tap = peer_tap;
    s->tap_ctx = &peer;
    n2net_set_static(s->h[0].n, IP_A, 0xffffff00u, IP_B, IP_B);
    EQ(n2net_open(s->h[0].n, N2NET_STREAM, &a), 0);
    return a;
}

/* Active open against the hand-made peer; *g = the final ACK, our side at sequence `irs`. */
static struct n2net_sock *peer_connect(struct sim *s, struct tseg *g, uint32_t irs, uint32_t wnd,
                                       const struct n2net_config *c)
{
    struct n2net_sock *a = peer_setup(s, c);
    EQ(n2net_connect(a, IP_B, 80), N2NET_EAGAIN);
    CHECK(next_seg(s, g, 100));
    EQ(g->flags, SYN);
    raw_tcp(s, g->sport, SYN | ACKF, irs, g->seq + 1, wnd, NULL, 0);
    CHECK(next_seg(s, g, 100));
    EQ(g->flags, ACKF);
    EQ(g->ack, irs + 1);
    EQ(n2net_connect(a, IP_B, 80), 0);
    return a;
}

static void t_rto_backoff(void)
{
    struct sim s;
    struct tseg g;
    struct n2net_sock *a = peer_connect(&s, &g, 1000, 60000, NULL);
    uint32_t t, last = 0, i, seq = g.seq;

    /* unanswered: every wait doubles, up to 60 s, 12 repetitions, then RST */
    EQ(n2net_send(a, "data", 4), 4);
    CHECK(next_seg(&s, &g, 100));
    EQ(g.seq, seq);
    EQ(g.len, 4);
    t = s.now;
    for (i = 0; i < 12; i++) {
        uint32_t d;
        CHECK(next_seg(&s, &g, 100000));
        EQ(g.seq, seq);
        EQ(g.len, 4);
        d = s.now - t;
        if (i) EQ(d, min32(2 * last, 60000));
        else CHECK(d >= 200 && d <= 1000);
        last = d;
        t = s.now;
    }
    CHECK(next_seg(&s, &g, 100000));
    EQ(g.flags & RST, RST);
    EQ(n2net_send(a, "x", 1), N2NET_ETIMEDOUT);
    n2net_close(a);
    sim_free(&s);
}

static void t_fast_retransmit(void)
{
    struct sim s;
    struct tseg g;
    struct n2net_sock *a = peer_connect(&s, &g, 1000, 60000, NULL);
    static uint8_t b[14600];
    uint32_t t = g.sport, una = g.seq, i, now, cwnd;

    EQ(n2net_send(a, b, sizeof b), sizeof b);
    for (i = 0; i < 3; i++) {                   /* initial window: the default MSS of 536, so 4 */
        CHECK(next_seg(&s, &g, 1));
        EQ(g.seq, una + 536 * i);
        EQ(g.len, 536);
    }
    CHECK(next_seg(&s, &g, 1));
    CHECK(!next_seg(&s, &g, 1));
    raw_tcp(&s, t, ACKF, 1001, una + 4 * 536, 60000, NULL, 0);
    una += 4 * 536;
    for (i = 0; i < 5; i++) CHECK(next_seg(&s, &g, 1));         /* slow start: one more */
    CHECK(!next_seg(&s, &g, 1));
    now = s.now;
    cwnd = a->cwnd;
    EQ(cwnd, 5 * 536);
    for (i = 0; i < 2; i++) {                   /* two duplicates repeat nothing: each lets a new one out (RFC 3042) */
        raw_tcp(&s, t, ACKF, 1001, una, 60000, NULL, 0);
        CHECK(next_seg(&s, &g, 1));
        EQ(g.seq, una + (5 + i) * 536);
        EQ(g.len, 536);
        CHECK(!next_seg(&s, &g, 1));
        EQ(a->cwnd, cwnd);
    }
    raw_tcp(&s, t, ACKF, 1001, una, 60000, NULL, 0);
    CHECK(next_seg(&s, &g, 1));
    EQ(g.seq, una);
    EQ(g.len, 536);
    EQ(a->ssthresh, 5 * 536 / 2);               /* the two extra ones do not count (RFC 5681 3.2) */
    EQ(a->recover, una + 7 * 536);              /* but recovery lasts until they have arrived too */
    CHECK(!next_seg(&s, &g, 1));
    CHECK(s.now - now < 10);                    /* long before the timer */
    /* partial ACK: the next hole at once (NewReno) */
    raw_tcp(&s, t, ACKF, 1001, una + 536, 60000, NULL, 0);
    do CHECK(next_seg(&s, &g, 1)); while (g.seq != una + 536 && g.len);
    EQ(g.seq, una + 536);
    raw_tcp(&s, t, ACKF, 1001, una + 536, 60000, NULL, 0);      /* recovery has its own rule for duplicates */
    CHECK(!next_seg(&s, &g, 1));
    CHECK(a->snd_max - a->snd_una <= a->cwnd);
    n2net_close(a);
    sim_free(&s);
}

/* When a duplicate ACK must not let anything new out. */
static void t_limited_transmit(void)
{
    struct sim s;
    struct tseg g;
    struct n2net_sock *a;
    static uint8_t b[14600];
    uint32_t t, una, i, k;

    for (k = 0; k < 4; k++) {
        /* k = 0: the peer's window is full; 1: half a segment is left of it; 2: nothing more to send;
         * 3: the timer has gone back to the first byte */
        static const uint32_t wnd[] = { 4 * 536, 4 * 536 + 268, 60000, 60000 };
        a = peer_connect(&s, &g, 1000, wnd[k], NULL);
        t = g.sport;
        una = g.seq;
        i = k == 2 ? 4 * 536 : sizeof b;
        EQ(n2net_send(a, b, i), i);
        for (i = 0; i < 4; i++) CHECK(next_seg(&s, &g, 1));
        CHECK(!next_seg(&s, &g, 1));
        if (k == 3) {
            CHECK(next_seg(&s, &g, 5000));
            EQ(g.seq, una);
        }
        for (i = 0; i < 2; i++) {
            raw_tcp(&s, t, ACKF, 1001, una, wnd[k], NULL, 0);
            CHECK(!next_seg(&s, &g, 1));
        }
        EQ(a->snd_max, una + 4 * 536);
        n2net_close(a);
        sim_free(&s);
    }
    /* After a timeout no recovery starts until everything sent before it has arrived: two
     * duplicates let two new segments out, and those that follow, none. */
    a = peer_connect(&s, &g, 1000, 60000, NULL);
    t = g.sport;
    una = g.seq;
    EQ(n2net_send(a, b, sizeof b), sizeof b);
    for (i = 0; i < 5; i++) CHECK(next_seg(&s, &g, 5000));
    EQ(g.seq, una);
    for (i = 1; i <= 2; i++) {
        raw_tcp(&s, t, ACKF, 1001, una + i * 536, 60000, NULL, 0);
        while (next_seg(&s, &g, 1)) {}
    }
    EQ(a->snd_nxt, una + 4 * 536);
    EQ(a->snd_max, una + 4 * 536);
    for (i = 1; i <= 6; i++) {
        raw_tcp(&s, t, ACKF, 1001, una + 2 * 536, 60000, NULL, 0);
        sim_run(&s, 1);
        EQ(a->snd_max, una + (4 + min32(i, 2)) * 536);
    }
    EQ(a->in_recovery, 0);
    n2net_close(a);
    sim_free(&s);
}

static void t_segments_in(void)
{
    struct sim s;
    struct tseg g;
    struct n2net_sock *a = peer_connect(&s, &g, 0xfffffff0u, 60000, NULL);      /* wraps soon */
    uint32_t t = g.sport, me = g.seq, r = 0xfffffff1u;
    char buf[100];

    /* pieces out of order, overlapping, repeated */
    raw_tcp(&s, t, ACKF, r + 10, me, 60000, "klmno", 5);
    CHECK(next_seg(&s, &g, 1));
    EQ(g.ack, r);
    raw_tcp(&s, t, ACKF, r + 20, me, 60000, "uvwxy", 5);
    raw_tcp(&s, t, ACKF, r + 13, me, 60000, "nopqrst", 7);
    raw_tcp(&s, t, ACKF, r + 5, me, 60000, "fgh", 3);
    raw_tcp(&s, t, ACKF, r + 5, me, 60000, "fgh", 3);
    raw_tcp(&s, t, ACKF | FIN, r + 25, me, 60000, "z", 1);      /* and the FIN too early */
    sim_run(&s, 5);
    EQ(n2net_recvfrom(a, buf, 100, NULL, NULL), N2NET_EAGAIN);
    raw_tcp(&s, t, ACKF, r - 0, me, 60000, "abcdefg", 7);
    sim_run(&s, 5);
    EQ(n2net_recvfrom(a, buf, 100, NULL, NULL), 8);
    peer.n = 0;
    raw_tcp(&s, t, ACKF, r + 6, me, 60000, "ghijk", 5);
    CHECK(next_seg(&s, &g, 1));
    EQ(g.ack, r + 27);
    EQ(n2net_recvfrom(a, buf + 8, 90, NULL, NULL), 18);
    CHECK(memcmp(buf + 8, "ijklmnopqrstuvwxyz", 18) == 0);
    EQ(n2net_recvfrom(a, buf, 100, NULL, NULL), 0);
    EQ(n2net_tcp_state(a), T_CLOSE_WAIT);
    n2net_close(a);
    CHECK(next_seg(&s, &g, 1));
    EQ(g.flags & FIN, FIN);
    raw_tcp(&s, t, ACKF, r + 27, me + 1, 60000, NULL, 0);
    sim_run(&s, 5);
    EQ(n2net_tcp_count(s.h[0].n), 0);
    sim_free(&s);
}

/* Data beyond the FIN, from a broken peer: it is forgotten with the FIN. */
static void t_data_after_fin(void)
{
    struct sim s;
    struct tseg g;
    struct n2net_sock *a = peer_connect(&s, &g, 1000, 60000, NULL);
    uint32_t t = g.sport, me = g.seq;
    char c;

    raw_tcp(&s, t, ACKF, 1002, me, 60000, "beyond", 6);
    sim_run(&s, 5);
    EQ(a->nooo, 1);
    raw_tcp(&s, t, ACKF | FIN, 1001, me, 60000, NULL, 0);
    sim_run(&s, 5);
    EQ(n2net_tcp_state(a), T_CLOSE_WAIT);
    EQ(a->rcv_nxt, 1002);
    EQ(a->nooo, 0);
    EQ(n2net_recvfrom(a, &c, 1, NULL, NULL), 0);
    n2net_close(a);
    sim_free(&s);
}

static void t_blind_attacks(void)
{
    struct sim s;
    struct tseg g;
    struct n2net_sock *a = peer_connect(&s, &g, 1000, 60000, NULL);
    uint32_t t = g.sport, me = g.seq, i;
    static uint8_t big[1400];
    char c;

    raw_tcp(&s, t, RST, 5000, 0, 0, NULL, 0);           /* in the window: challenge */
    CHECK(next_seg(&s, &g, 1));
    EQ(g.flags, ACKF);
    EQ(g.ack, 1001);
    raw_tcp(&s, t, RST, 900, 0, 0, NULL, 0);            /* outside: silence */
    raw_tcp(&s, t, RST, 1001 + 40000, 0, 0, NULL, 0);
    CHECK(!next_seg(&s, &g, 1));
    raw_tcp(&s, t, SYN, 3000, 0, 100, NULL, 0);         /* SYN: challenge */
    CHECK(next_seg(&s, &g, 1));
    EQ(g.flags, ACKF);
    raw_tcp(&s, t, ACKF, 1001, me + 100, 100, "x", 1);  /* acknowledges what was never sent */
    CHECK(next_seg(&s, &g, 1));
    EQ(g.ack, 1001);
    raw_tcp(&s, t, 0, 1001, me, 100, "x", 1);           /* no ACK flag */
    CHECK(!next_seg(&s, &g, 100));
    /* more data than the window: only what fits is taken */
    for (i = 0; i < 24; i++) raw_tcp(&s, t, ACKF, 1001 + i * 1400, me, 60000, big, 1400);
    sim_run(&s, 100);
    EQ(peer.n > 0, 1);
    while (next_seg(&s, &g, 1)) {}
    raw_tcp(&s, t, ACKF, 1001 + 32768, me, 60000, "y", 1);      /* zero window now */
    CHECK(next_seg(&s, &g, 1));
    EQ(g.ack, 1001 + 32768);
    EQ(g.wnd, 0);
    EQ(n2net_tcp_state(a), T_ESTABLISHED);
    raw_tcp(&s, t, RST, 1001 + 32768, 0, 0, NULL, 0);   /* the exact number */
    sim_run(&s, 5);
    EQ(n2net_recvfrom(a, &c, 1, NULL, NULL), N2NET_ECONNRESET);
    n2net_close(a);
    /* nothing listens: RST with the right numbers */
    raw_tcp(&s, 99, SYN, 7, 0, 100, NULL, 0);
    CHECK(next_seg(&s, &g, 1));
    EQ(g.flags, RST | ACKF);
    EQ(g.ack, 8);
    raw_tcp(&s, 99, ACKF, 7, 55, 100, "abc", 3);
    CHECK(next_seg(&s, &g, 1));
    EQ(g.flags, RST);
    EQ(g.seq, 55);
    raw_tcp(&s, 99, RST, 7, 0, 100, NULL, 0);
    CHECK(!next_seg(&s, &g, 1));
    sim_free(&s);
}

/* Two ends that disagree about the sequence numbers (somebody on the way added
 * data to both) must not answer each other's ACKs for ever, as fast as the link goes. */
static void t_ack_war(void)
{
    struct sim s;
    struct link_cfg l;
    struct n2net_sock *a, *b;
    unsigned before;

    memset(&l, 0, sizeof l);
    l.delay_ms = 1;
    sim_two(&s, 5, &l, NULL);
    CHECK(make_pair(&s, 80, &a, &b, 1000));
    sim_run(&s, 1000);
    a->rcv_nxt += 10;
    b->rcv_nxt += 10;
    EQ(n2net_send(a, "x", 1), 1);
    before = s.sent;
    sim_run(&s, 10000);
    CHECK(s.sent - before < 100);
    n2net_close(a);
    n2net_close(b);
    sim_free(&s);
}

/* RFC 5961 5: the ACK field of a segment far in the past says nothing. */
static void t_blind_ack(void)
{
    struct sim s;
    struct tseg g;
    struct n2net_sock *a = peer_connect(&s, &g, 1000, 60000, NULL);
    uint32_t t = g.sport, me = g.seq;

    EQ(n2net_send(a, "data", 4), 4);
    CHECK(next_seg(&s, &g, 1));
    raw_tcp(&s, t, ACKF, 1001 - 0x40000000u, me + 4, 60000, NULL, 0);
    sim_run(&s, 5);
    EQ(a->snd_una, me);                 /* still waiting for a real one */
    raw_tcp(&s, t, ACKF, 1000, me + 4, 60000, NULL, 0);
    sim_run(&s, 5);
    EQ(a->snd_una, me + 4);             /* a keep-alive or a late one is fine */
    n2net_close(a);
    sim_free(&s);
}

/* SYNs from addresses that never answer must not shut out everybody else. */
static void t_syn_flood(void)
{
    struct sim s;
    struct tseg g;
    struct n2net_sock *l = peer_setup(&s, NULL), *c = NULL;
    uint32_t i;

    EQ(n2net_bind(l, 0, 99), 0);
    EQ(n2net_listen(l, 4), 0);
    for (i = 0; i < 40; i++) {
        raw_sport = 1000 + i;
        raw_tcp(&s, 99, SYN, 7, 0, 100, NULL, 0);
        sim_run(&s, 100);
    }
    raw_sport = 80;
    peer.n = 0;
    for (i = 0; i < 5; i++) {           /* an honest client repeats its SYN */
        raw_tcp(&s, 99, SYN, 1000, 0, 60000, NULL, 0);
        while (next_seg(&s, &g, 1000))
            if (g.flags == (SYN | ACKF) && g.ack == 1001) break;
        if (g.flags == (SYN | ACKF) && g.ack == 1001) break;
    }
    CHECK(i < 5);
    raw_tcp(&s, 99, ACKF, 1001, g.seq + 1, 60000, NULL, 0);
    sim_run(&s, 5);
    EQ(n2net_accept(l, &c, NULL, NULL), 0);
    if (c) n2net_close(c);
    n2net_close(l);
    sim_free(&s);
}

static void t_simultaneous(void)
{
    struct sim s;
    struct tseg g;
    struct n2net_config c;
    struct n2net_sock *a;
    uint32_t t, me, i;
    char ch;

    n2net_default_config(&c);
    c.tcp_msl_ms = 1000;
    for (i = 0; i < 2; i++) {
        /* simultaneous open: both send a SYN */
        a = peer_setup(&s, &c);
        EQ(n2net_connect(a, IP_B, 80), N2NET_EAGAIN);
        CHECK(next_seg(&s, &g, 100));
        t = g.sport;
        me = g.seq;
        raw_tcp(&s, t, SYN, 5000, 0, 60000, NULL, 0);
        CHECK(next_seg(&s, &g, 1));
        EQ(g.flags, SYN | ACKF);
        EQ(g.seq, me);
        EQ(g.ack, 5001);
        EQ(n2net_tcp_state(a), T_SYN_RCVD);
        if (i) raw_tcp(&s, t, SYN | ACKF, 5000, me + 1, 60000, NULL, 0);
        else raw_tcp(&s, t, ACKF, 5001, me + 1, 60000, NULL, 0);
        sim_run(&s, 5);
        EQ(n2net_connect(a, IP_B, 80), 0);
        /* simultaneous close: the FINs cross */
        n2net_shutdown(a, N2NET_SHUT_WR);
        CHECK(next_seg(&s, &g, 100));
        while (!(g.flags & FIN) && next_seg(&s, &g, 100)) {}
        EQ(g.flags & FIN, FIN);
        EQ(n2net_tcp_state(a), T_FIN_WAIT_1);
        raw_tcp(&s, t, FIN | ACKF, 5001, me + 1, 60000, NULL, 0);
        CHECK(next_seg(&s, &g, 1));
        EQ(g.ack, 5002);
        EQ(n2net_tcp_state(a), T_CLOSING);
        raw_tcp(&s, t, ACKF, 5002, me + 2, 60000, NULL, 0);
        sim_run(&s, 5);
        EQ(n2net_tcp_state(a), T_TIME_WAIT);
        EQ(n2net_recvfrom(a, &ch, 1, NULL, NULL), 0);
        sim_run(&s, 1500);
        raw_tcp(&s, t, FIN | ACKF, 5001, me + 2, 60000, NULL, 0);       /* its FIN again: ACK, timer restarts */
        CHECK(next_seg(&s, &g, 1));
        EQ(g.ack, 5002);
        raw_tcp(&s, t, RST, 5002, 0, 0, NULL, 0);                       /* no assassination */
        sim_run(&s, 1500);
        EQ(n2net_tcp_state(a), T_TIME_WAIT);
        sim_run(&s, 1000);
        EQ(n2net_tcp_state(a), T_CLOSED);
        n2net_close(a);
        sim_free(&s);
    }
}

static void t_reset_every_state(void)
{
    /* The peer resets us in each state; and in FIN_WAIT_2 it just disappears. */
    int st;
    for (st = T_SYN_SENT; st <= T_FIN_WAIT_2 + 1; st++) {
        struct sim s;
        struct tseg g;
        struct n2net_sock *a;
        uint32_t t, me, rseq = 1001;
        if (st == T_SYN_RCVD) continue;
        if (st == T_SYN_SENT) {
            a = peer_setup(&s, NULL);
            EQ(n2net_connect(a, IP_B, 80), N2NET_EAGAIN);
            CHECK(next_seg(&s, &g, 100));
            raw_tcp(&s, g.sport, RST | ACKF, 0, g.seq + 9, 0, NULL, 0); /* wrong number */
            raw_tcp(&s, g.sport, ACKF, 0, g.seq + 9, 0, NULL, 0);
            CHECK(next_seg(&s, &g, 1));
            EQ(g.flags, RST);
            EQ(n2net_tcp_state(a), T_SYN_SENT);
            n2net_close(a);
            sim_free(&s);
            continue;
        }
        a = peer_connect(&s, &g, 1000, 60000, NULL);
        t = g.sport;
        me = g.seq;
        if (st == T_FIN_WAIT_1 || st == T_FIN_WAIT_2 || st == T_FIN_WAIT_2 + 1) {
            n2net_shutdown(a, N2NET_SHUT_WR);
            CHECK(next_seg(&s, &g, 1));
        }
        if (st >= T_FIN_WAIT_2) {
            raw_tcp(&s, t, ACKF, rseq, me + 1, 60000, NULL, 0);
            sim_run(&s, 1);
            EQ(n2net_tcp_state(a), T_FIN_WAIT_2);
        }
        if (st == T_FIN_WAIT_2 + 1) {           /* also closed: must not stay forever */
            n2net_close(a);
            sim_run(&s, 59000);
            EQ(n2net_tcp_count(s.h[0].n), 1);
            sim_run(&s, 2000);
            EQ(n2net_tcp_count(s.h[0].n), 0);
            sim_free(&s);
            continue;
        }
        raw_tcp(&s, t, RST, rseq, 0, 0, NULL, 0);
        sim_run(&s, 1);
        EQ(n2net_tcp_state(a), T_CLOSED);
        EQ(n2net_send(a, "", 1), N2NET_ECONNRESET);
        n2net_close(a);
        sim_free(&s);
    }
}

static void t_nagle_sws(void)
{
    struct sim s;
    struct tseg g;
    struct n2net_sock *a = peer_connect(&s, &g, 1000, 1000, NULL);
    uint32_t t = g.sport, me = g.seq, i;
    static uint8_t big[5000];

    for (i = 0; i < 10; i++) EQ(n2net_send(a, "k", 1), 1);
    CHECK(next_seg(&s, &g, 1));
    EQ(g.len, 1);
    CHECK(!next_seg(&s, &g, 1));                /* the rest waits for the ACK */
    raw_tcp(&s, t, ACKF, 1001, me + 1, 1000, NULL, 0);
    CHECK(next_seg(&s, &g, 1));
    EQ(g.len, 9);
    raw_tcp(&s, t, ACKF, 1001, me + 10, 1000, NULL, 0);
    n2net_setopt(a, N2NET_IPPROTO_TCP, N2NET_TCP_NODELAY, 1);
    sim_run(&s, 1);
    for (i = 0; i < 3; i++) EQ(n2net_send(a, "k", 1), 1);
    for (i = 0; i < 3; i++) CHECK(next_seg(&s, &g, 1));
    n2net_setopt(a, N2NET_IPPROTO_TCP, N2NET_TCP_NODELAY, 0);
    /* a window of 20 bytes is not worth a segment until the persist timer says so */
    raw_tcp(&s, t, ACKF, 1001, me + 13, 20, NULL, 0);
    sim_run(&s, 1);
    EQ(n2net_send(a, big, sizeof big), sizeof big);
    CHECK(!next_seg(&s, &g, 50));
    CHECK(next_seg(&s, &g, 5000));
    EQ(g.len, 20);
    raw_tcp(&s, t, ACKF, 1001, me + 33, 0, NULL, 0);            /* closed: probes of one byte */
    CHECK(next_seg(&s, &g, 5000));
    EQ(g.len, 1);
    EQ(g.seq, me + 33);
    raw_tcp(&s, t, ACKF, 1001, me + 33, 0, NULL, 0);
    CHECK(next_seg(&s, &g, 5000));
    EQ(g.len, 1);
    raw_tcp(&s, t, ACKF, 1001, me + 33, 3000, NULL, 0);         /* open: at once, from the same byte */
    CHECK(next_seg(&s, &g, 5));
    EQ(g.seq, me + 33);
    EQ(g.len, 536);
    n2net_close(a);
    sim_free(&s);
}

static void t_fin_and_window(void)
{
    struct sim s;
    struct tseg g;
    struct n2net_sock *a = peer_connect(&s, &g, 1000, 0, NULL);
    uint32_t t = g.sport, me = g.seq;
    char b[8];

    /* nothing but a FIN to send, and the window is closed: the probe carries it */
    n2net_shutdown(a, N2NET_SHUT_WR);
    CHECK(!next_seg(&s, &g, 50));
    CHECK(next_seg(&s, &g, 5000));
    EQ(g.flags & FIN, FIN);
    EQ(g.seq, me);
    raw_tcp(&s, t, ACKF, 1001, me + 1, 0, NULL, 0);
    sim_run(&s, 5);
    EQ(n2net_tcp_state(a), T_FIN_WAIT_2);
    /* data that arrives after SHUT_RD is acknowledged and forgotten */
    n2net_shutdown(a, N2NET_SHUT_RD);
    raw_tcp(&s, t, ACKF, 1001, me + 1, 0, "abc", 3);
    CHECK(next_seg(&s, &g, 100));
    EQ(g.ack, 1004);
    EQ(n2net_recvfrom(a, b, 8, NULL, NULL), 0);
    n2net_close(a);
    sim_free(&s);

    /* the window fits the data exactly, not the FIN */
    a = peer_connect(&s, &g, 1000, 4, NULL);
    t = g.sport;
    me = g.seq;
    n2net_send(a, "0123456", 7);
    n2net_shutdown(a, N2NET_SHUT_WR);
    CHECK(next_seg(&s, &g, 5000));
    EQ(g.len, 4);
    EQ(g.flags & FIN, 0);
    raw_tcp(&s, t, ACKF, 1001, me + 4, 3, NULL, 0);
    CHECK(next_seg(&s, &g, 5000));
    EQ(g.len, 3);
    raw_tcp(&s, t, ACKF, 1001, me + 7, 10, NULL, 0);
    if (!(g.flags & FIN)) CHECK(next_seg(&s, &g, 5000));
    EQ(g.flags & FIN, FIN);
    n2net_close(a);
    sim_free(&s);
}

static void t_icmp_and_garbage(void)
{
    struct sim s;
    struct n2net_sock *a = peer_setup(&s, NULL);
    uint8_t ic[60];
    struct tseg g;
    const struct n2net_stats *st = n2net_get_stats(s.h[0].n);
    uint32_t bad;

    EQ(n2net_connect(a, IP_B, 80), N2NET_EAGAIN);
    while (!peer.n) sim_step(&s, s.now + 100);
    memset(ic, 0, sizeof ic);
    ic[0] = 3;
    ic[1] = 1;                                  /* host unreachable, about our SYN */
    memcpy(ic + 8, peer.f[0] + 14, 28);
    put16(ic + 2, n2n_fold(n2n_sum(0, ic, 36)));
    raw_ip(&s, IP_B, IP_A, PROTO_ICMP, ic, 36);
    sim_run(&s, 1);
    EQ(n2net_connect(a, IP_B, 80), N2NET_EHOSTUNREACH);
    peer.n = 0;
    ic[2] ^= 1;
    bad = st->bad_checksum;
    raw_ip(&s, IP_B, IP_A, PROTO_ICMP, ic, 36);
    sim_run(&s, 1);
    EQ(st->bad_checksum, bad + 1);
    raw_udp(&s, IP_B, 9, IP_A, 9, ic, 10);      /* closed port: ICMP port unreachable, once */
    sim_run(&s, 1);
    EQ(peer.n, 1);
    EQ(peer.f[0][23], PROTO_ICMP);
    EQ(peer.f[0][34], 3);
    EQ(peer.f[0][35], 3);
    peer.n = 0;
    raw_udp(&s, IP_B, 9, IP_A | 255, 9, ic, 10);        /* never about a broadcast */
    CHECK(!next_seg(&s, &g, 10));
    EQ(peer.n, 0);
    n2net_close(a);
    sim_free(&s);
}

/* ================================================================ fragments */

/* An echo request in d: len bytes of ICMP in all. */
static void echo_request(uint8_t *d, uint32_t len)
{
    uint32_t i;
    memset(d, 0, 8);
    d[0] = 8;
    put32(d + 4, 0x12340001u);
    for (i = 8; i < len; i++) d[i] = pattern(1, i);
    put16(d + 2, n2n_fold(n2n_sum(0, d, len)));
}

/* No frame carries this much: it is what reassembly will hand over. The answer is cut
 * to what fits in a frame (RFC 1122 3.2.2.6). */
static void t_big_echo(void)
{
    struct sim s;
    struct n2net_sock *a = peer_setup(&s, NULL);
    static uint8_t d[20 + 8 + 4000];
    const uint8_t *f = peer.f[0];

    n2net_close(a);
    d[0] = 0x45;
    put16(d + 2, sizeof d);
    d[8] = 64;
    d[9] = PROTO_ICMP;
    put32(d + 12, IP_B);
    put32(d + 16, IP_A);
    put16(d + 10, n2n_fold(n2n_sum(0, d, 20)));
    echo_request(d + 20, 4008);
    n2n_enter(s.h[0].n);
    n2n_ip_input(s.h[0].n, d, sizeof d, 0);
    n2n_leave(s.h[0].n);
    sim_run(&s, 10);
    EQ(peer.n, 1);
    EQ(peer.len[0], 1514);
    EQ(f[34], 0);
    EQ(n2n_fold(n2n_sum(0, f + 34, 1480)), 0);
    CHECK(memcmp(f + 38, d + 24, 1476) == 0);
    sim_free(&s);
}

/* A socket on port 7 of the stack, against the hand-made peer, after a first datagram in
 * pieces: the table exists from here on, and frag_idle() knows what an idle stack holds. */
static uint8_t whole[65535];            /* the transport datagram being sent */
static size_t idle_bytes;

static void frag_idle(struct sim *s)
{
    int i;
    EQ(s->h[0].live, idle_bytes);
    EQ(s->h[0].n->frag_cost, 0);
    for (i = 0; i < FRAG_SLOTS; i++) EQ(s->h[0].n->frag[i].state, FRAG_FREE);
}

/* Fills `whole` with a UDP datagram of size bytes to port 7; returns its length, header included. */
static uint32_t make_udp(uint32_t size, uint32_t key)
{
    static uint8_t d[65535];
    uint32_t i;
    for (i = 0; i < size; i++) d[i] = pattern(key, i);
    return udp_bytes(whole, IP_B, 9, IP_A, 7, d, size);
}

/* Bytes [from, to) of the datagram in `whole`, which has len. */
static void piece(struct sim *s, uint32_t id, uint32_t from, uint32_t to, uint32_t len)
{
    raw_frag(s, IP_B, IP_A, PROTO_UDP, id, from, to < len, whole + from, to - from);
}

/* Is the next datagram that one, and whole? */
static int got_udp(struct n2net_sock *u, uint32_t size, uint32_t key)
{
    static uint8_t in[65535];
    uint32_t i;
    if (n2net_recvfrom(u, in, sizeof in, NULL, NULL) != (int)size) return 0;
    for (i = 0; i < size; i++)
        if (in[i] != pattern(key, i)) return 0;
    return 1;
}
#define NOTHING(u) EQ(n2net_recvfrom(u, whole, 1, NULL, NULL), N2NET_EAGAIN)

static struct n2net_sock *frag_setup(struct sim *s, const struct n2net_config *c)
{
    struct n2net_sock *u, *a = peer_setup(s, c);
    n2net_close(a);
    EQ(n2net_open(s->h[0].n, N2NET_DGRAM, &u), 0);
    EQ(n2net_bind(u, 0, 7), 0);
    raw_pieces(s, PROTO_UDP, 0xffff, whole, make_udp(1473, 0), 1480);
    sim_run(s, 1);
    CHECK(got_udp(u, 1473, 0));
    idle_bytes = s->h[0].live;
    frag_idle(s);
    return u;
}

static void t_frag_orders(void)
{
    static const uint8_t order[6][3] = { { 0, 1, 2 }, { 0, 2, 1 }, { 1, 0, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 2, 1, 0 } };
    static const uint32_t at[] = { 0, 1480, 2960, 4008 }, sizes[] = { 1480, 552 };
    struct sim s;
    struct n2net_sock *u = frag_setup(&s, NULL);
    const struct n2net_stats *st = n2net_get_stats(s.h[0].n);
    uint32_t i, j, k, len, off;

    for (i = 0; i < 6; i++) {
        len = make_udp(4000, i);
        for (j = 0; j < 3; j++) {
            NOTHING(u);
            piece(&s, i, at[order[i][j]], at[order[i][j] + 1], len);
            sim_run(&s, 1);
        }
        CHECK(got_udp(u, 4000, i));
        NOTHING(u);
        frag_idle(&s);
    }
    /* the longest there is, in 45 and in 119 pieces: forwards, backwards, from the middle */
    for (i = 0; i < 2; i++) {
        for (j = 0; j < 3; j++) {
            uint32_t n;
            len = make_udp(65507, j);
            n = (len + sizes[i] - 1) / sizes[i];
            for (k = 0; k < n; k++) {
                off = (j == 0 ? k : j == 1 ? n - 1 - k : (k + n / 2) % n) * sizes[i];
                piece(&s, 100 + j, off, min32(off + sizes[i], len), len);
                sim_run(&s, 1);
            }
            CHECK(got_udp(u, 65507, j));
            NOTHING(u);
            frag_idle(&s);
        }
    }
    EQ(st->ip_reassembled, 1 + 6 + 6);
    EQ(st->ip_frags, 2 + 18 + 3 * 45 + 3 * 119);
    EQ(st->ip_frag_dropped + st->ip_frag_overlaps + st->ip_frag_timeouts + st->ip_frag_evicted, 0);
    n2net_close(u);
    sim_free(&s);
}

static void t_frag_mixed(void)
{
    struct sim s;
    struct n2net_sock *u = frag_setup(&s, NULL);
    const struct n2net_stats *st = n2net_get_stats(s.h[0].n);
    static uint8_t other[5][2008], in[2000];
    uint32_t i, len;

    /* the same identification: only source, destination and protocol tell them apart */
    for (i = 0; i < 5; i++) {
        uint32_t src = i == 1 ? N2NET_IP(10, 0, 0, 3) : IP_B, dst = i == 2 ? IP_A | 255 : IP_A;
        memset(whole, (int)('a' + i), 2000);
        memcpy(in, whole, 2000);
        if (i == 3) echo_request(other[i], 2008);
        else udp_bytes(other[i], src, 9, dst, 7, in, 2000);
    }
    for (i = 0; i < 8; i++) {           /* first pieces of all, then the rest */
        uint32_t k = i % 4, off = i < 4 ? 0 : 1000;
        raw_frag(&s, k == 1 ? N2NET_IP(10, 0, 0, 3) : IP_B, k == 2 ? IP_A | 255 : IP_A, k == 3 ? PROTO_ICMP : PROTO_UDP,
                 5, off, i < 4, other[k] + off, i < 4 ? 1000 : 1008);
    }
    raw_frag(&s, IP_B, IP_A, PROTO_UDP, 6, 1000, 0, other[4] + 1000, 1008);
    raw_frag(&s, IP_B, IP_A, PROTO_UDP, 6, 0, 1, other[4], 1000);
    peer.n = 0;
    sim_run(&s, 2);
    for (i = 0; i < 5; i++) {
        if (i == 3) continue;
        EQ(n2net_recvfrom(u, in, sizeof in, NULL, NULL), 2000);
        EQ(in[0], 'a' + i);
        EQ(memcmp(in, in + 1, 1999), 0);
    }
    NOTHING(u);
    EQ(peer.n, 1);                      /* the answer to the ping */
    EQ(peer.f[0][34], 0);
    frag_idle(&s);

    /* a whole datagram with the key of an incomplete one leaves it alone (RFC 6864 4) */
    len = make_udp(4000, 1);
    piece(&s, 7, 0, 1480, len);
    raw_frag(&s, IP_B, IP_A, PROTO_UDP, 7, 0, 0, other[4], 0 + udp_bytes(other[4], IP_B, 9, IP_A, 7, in, 500));
    piece(&s, 7, 1480, 2960, len);
    piece(&s, 7, 2960, len, len);
    sim_run(&s, 1);
    EQ(n2net_recvfrom(u, in, sizeof in, NULL, NULL), 500);
    CHECK(got_udp(u, 4000, 1));
    frag_idle(&s);

    /* every piece twice: once delivered. The last copy comes after that: it waits for a rest that will not come. */
    for (i = 0; i < 6; i++) piece(&s, 8, i / 2 * 1480, min32((i / 2 + 1) * 1480, len), len);
    sim_run(&s, 1);
    CHECK(got_udp(u, 4000, 1));
    NOTHING(u);
    CHECK(s.h[0].n->frag_cost > 0);
    sim_run(&s, 61000);
    frag_idle(&s);
    EQ(st->ip_frag_overlaps, 0);

    /* options in every piece: only the data counts, and the header that remains is the first one's */
    raw_opts = 8;
    len = make_udp(3000, 2);
    for (i = 0; i < 3; i++) piece(&s, 9, (2 - i) * 1448, min32((3 - i) * 1448, len), len);
    sim_run(&s, 1);
    CHECK(got_udp(u, 3000, 2));
    /* with them a datagram of the longest data has too long a header: there is no such thing */
    raw_pieces(&s, PROTO_UDP, 10, whole, make_udp(65507, 2), 1448);
    sim_run(&s, 1);
    NOTHING(u);
    raw_opts = 0;
    frag_idle(&s);
    n2net_close(u);
    sim_free(&s);
}

static void t_frag_timeout(void)
{
    struct sim s;
    struct n2net_sock *u = frag_setup(&s, NULL);
    struct n2net *n = s.h[0].n;
    const struct n2net_stats *st = n2net_get_stats(n);
    const uint8_t *f = peer.f[0];
    uint32_t len = make_udp(4000, 1), i;

    /* not the first piece: silence. (No ARP entry exists yet: the only timer is ours.) */
    EQ(n2net_next_timeout(n), N2NET_NEVER);
    piece(&s, 1, 1480, 2960, len);
    sim_step(&s, s.now + 1);
    EQ(n2net_next_timeout(n), FRAG_TIMEOUT_MS);
    sim_run(&s, 59900);
    CHECK(s.h[0].live > idle_bytes + 1480);
    sim_run(&s, 200);
    frag_idle(&s);
    EQ(peer.n, 0);
    EQ(st->ip_frag_timeouts, 1);
    EQ(n2net_next_timeout(n), N2NET_NEVER);
    /* the first piece: its sender hears about it, once */
    piece(&s, 2, 0, 1480, len);
    sim_run(&s, 59900);
    EQ(peer.n, 0);
    sim_run(&s, 200);
    EQ(peer.n, 1);
    EQ(peer.len[0], 34 + 8 + 28);
    EQ(f[23], PROTO_ICMP);
    EQ(f[34], 11);
    EQ(f[35], 1);
    EQ(n2n_fold(n2n_sum(0, f + 34, 36)), 0);
    EQ(get16(f + 42 + 4), 2);                   /* it quotes the packet */
    EQ(get16(f + 42 + 6), 0x2000);
    EQ(get32(f + 42 + 12), IP_B);
    CHECK(memcmp(f + 62, whole, 8) == 0);
    frag_idle(&s);
    peer.n = 0;
    sim_run(&s, 600000);
    EQ(peer.n, 0);
    EQ(n2net_next_timeout(n), N2NET_NEVER);
    /* more pieces do not buy more time */
    for (i = 0; i < 3; i++) {
        piece(&s, 3, i * 480, i * 480 + 480, len);
        sim_run(&s, 20000);
    }
    sim_run(&s, 100);
    frag_idle(&s);
    piece(&s, 3, 1440, 2920, len);
    piece(&s, 3, 2920, len, len);
    sim_run(&s, 100);
    NOTHING(u);
    sim_run(&s, 61000);
    /* never about an ICMP error, a broadcast */
    peer.n = 0;
    memset(whole, 0, 100);
    whole[0] = 3;
    raw_frag(&s, IP_B, IP_A, PROTO_ICMP, 4, 0, 1, whole, 80);
    raw_frag(&s, IP_B, IP_A | 255, PROTO_UDP, 4, 0, 1, whole, 80);
    sim_run(&s, 61000);
    EQ(peer.n, 0);
    EQ(st->ip_frag_timeouts, 6);
    frag_idle(&s);
    n2net_close(u);
    sim_free(&s);
}

/* What is above IP, when a datagram exceeds a frame. */
static void t_frag_consumers(void)
{
    struct sim s;
    struct tseg g;
    struct n2net_sock *a = peer_connect(&s, &g, 1000, 60000, NULL), *u;
    struct n2net *n = s.h[0].n;
    static uint8_t data[5000], in[5000];
    const uint8_t *f = peer.f[0];
    uint32_t i, len;

    for (i = 0; i < sizeof data; i++) data[i] = pattern(3, i);
    len = tcp_bytes(whole, g.sport, ACKF, 1001, g.seq, 60000, data, 5000);
    raw_pieces(&s, PROTO_TCP, 1, whole, len, 1480);
    CHECK(next_seg(&s, &g, 100));
    EQ(g.ack, 1001 + 5000);
    EQ(n2net_recvfrom(a, in, sizeof in, NULL, NULL), 5000);
    CHECK(memcmp(data, in, 5000) == 0);
    n2net_close(a);
    sim_run(&s, 10);

    peer.n = 0;                         /* ping -s 4000: what fits in a frame comes back */
    echo_request(whole, 4008);
    raw_pieces(&s, PROTO_ICMP, 2, whole, 4008, 1480);
    sim_run(&s, 10);
    EQ(peer.n, 1);
    EQ(peer.len[0], 1514);
    EQ(f[34], 0);
    EQ(n2n_fold(n2n_sum(0, f + 34, 1480)), 0);
    CHECK(memcmp(f + 38, whole + 4, 1476) == 0);

    peer.n = 0;                         /* a closed port: the error quotes the header of the whole */
    raw_pieces(&s, PROTO_UDP, 3, whole, make_udp(3000, 1), 1480);
    sim_run(&s, 10);
    EQ(peer.n, 1);
    EQ(f[34], 3);
    EQ(f[35], 3);
    EQ(get16(f + 44), 3028);
    EQ(get16(f + 48), 0);
    EQ(n2n_fold(n2n_sum(0, f + 42, 20)), 0);
    CHECK(memcmp(f + 62, whole, 8) == 0);
    peer.n = 0;                         /* an unknown protocol: one error for all the pieces, and nothing kept */
    raw_pieces(&s, 99, 4, whole, 4000, 1480);
    sim_run(&s, 10);
    EQ(peer.n, 1);
    EQ(f[34], 3);
    EQ(f[35], 2);
    EQ(n->frag_cost, 0);

    /* a datagram longer than the queue of a socket: whole if the queue is empty, else lost whole */
    EQ(n2net_open(n, N2NET_DGRAM, &u), 0);
    EQ(n2net_bind(u, 0, 7), 0);
    for (i = 0; i < 4; i++) raw_pieces(&s, PROTO_UDP, 10 + i, whole, make_udp(65507, i), 1480);
    sim_run(&s, 1);
    CHECK(s.h[0].live < 80000);
    CHECK(got_udp(u, 65507, 0));
    NOTHING(u);
    raw_udp(&s, IP_B, 9, IP_A, 7, data, 10);
    raw_pieces(&s, PROTO_UDP, 20, whole, make_udp(65507, 1), 1480);
    raw_pieces(&s, PROTO_UDP, 21, whole, make_udp(30000, 2), 1480);
    sim_run(&s, 1);
    EQ(n2net_recvfrom(u, in, 5000, NULL, NULL), 10);
    EQ(n2net_recvfrom(u, in, 5000, NULL, NULL), 5000);  /* cut to the caller's buffer: the rest is gone */
    for (i = 0; i < 5000; i++) CHECK(in[i] == pattern(2, i));
    NOTHING(u);
    EQ(n->frag_cost, 0);
    n2net_close(u);
    sim_free(&s);
}

static void t_frag_no_memory(void)
{
    struct n2net_config c;
    struct sim s;
    struct n2net_sock *u;
    uint32_t k, len;

    /* table, three pieces, the whole, the copy in the queue: at most that datagram is lost */
    for (k = 1; k <= 7; k++) {
        u = peer_setup(&s, NULL);
        n2net_close(u);
        EQ(n2net_open(s.h[0].n, N2NET_DGRAM, &u), 0);
        EQ(n2net_bind(u, 0, 7), 0);
        sim_run(&s, 1);
        len = make_udp(4000, k);
        s.h[0].fail_at = k;
        raw_pieces(&s, PROTO_UDP, 1, whole, len, 1480);
        sim_run(&s, 1);
        if (k == 7) CHECK(got_udp(u, 4000, k));
        NOTHING(u);
        s.h[0].fail_at = 0;
        raw_pieces(&s, PROTO_UDP, 2, whole, make_udp(4000, 9), 1480);
        sim_run(&s, 1);
        CHECK(got_udp(u, 4000, 9));
        /* a piece lost for lack of memory is like one lost on the way: its copy completes the rest */
        if (k >= 1 && k <= 4) {
            uint32_t at = k <= 2 ? 0 : (k - 2) * 1480;
            make_udp(4000, k);
            piece(&s, 1, at, min32(at + 1480, len), len);
            sim_run(&s, 1);
            CHECK(got_udp(u, 4000, k));
        }
        EQ(s.h[0].n->frag_cost, 0);
        n2net_close(u);
        sim_free(&s);
    }
    /* incomplete ones when the address changes, and at the end */
    u = frag_setup(&s, NULL);
    len = make_udp(4000, 1);
    piece(&s, 1, 0, 1480, len);
    piece(&s, 2, 1480, 2960, len);
    sim_run(&s, 1);
    CHECK(s.h[0].n->frag_cost > 3000);
    n2net_set_static(s.h[0].n, N2NET_IP(10, 0, 0, 7), 0xffffff00u, 0, 0);
    frag_idle(&s);
    n2net_set_static(s.h[0].n, IP_A, 0xffffff00u, 0, 0);
    piece(&s, 1, 0, 1480, len);
    sim_run(&s, 1);
    n2net_close(u);
    sim_free(&s);
    /* switched off: as it always was */
    n2net_default_config(&c);
    c.ip_frag_bytes = 0;
    u = peer_setup(&s, &c);
    n2net_close(u);
    raw_pieces(&s, PROTO_UDP, 1, whole, len, 1480);
    sim_run(&s, 1);
    EQ(n2net_get_stats(s.h[0].n)->rx_dropped, 3);
    CHECK(s.h[0].n->frag == NULL);
    sim_free(&s);
}

/* Overlaps and contradictions: the datagram is lost, late pieces included, in silence. */
static void t_frag_overlap(void)
{
    /* what is there first, then what does not go with it: from, to, is it the last one? */
    static const struct { uint32_t a, b; int last; uint32_t c, d; int last2; } cases[] = {
        { 1600, 2400, 0, 1200, 1608, 0 },       /* 8 bytes at its front */
        { 1600, 2400, 0, 2392, 3000, 0 },       /* and at its back */
        { 1600, 2400, 0, 1800, 1808, 0 },       /* inside */
        { 1600, 2400, 0, 1592, 2408, 0 },       /* around */
        { 1600, 2400, 0, 1600, 2392, 0 }, { 1600, 2400, 0, 1600, 2408, 0 }, { 1600, 2400, 0, 1608, 2400, 0 },
        { 1600, 2400, 0, 1600, 2400, 1 },       /* the same bytes, but now they are the last */
        { 0, 800, 0, 0, 8, 0 },                 /* another transport header */
        { 2960, 4008, 1, 2960, 3960, 1 },       /* two ends */
        { 2960, 4008, 1, 1480, 2000, 1 }, { 1480, 2000, 1, 2960, 4008, 1 },
        { 2960, 4008, 1, 4008, 4408, 0 },       /* data beyond the end, after it and before it */
        { 4008, 4408, 0, 2960, 4008, 1 }, { 1480, 2000, 1, 2960, 3600, 0 },
    };
    struct sim s;
    struct n2net_sock *u = frag_setup(&s, NULL);
    const struct n2net_stats *st = n2net_get_stats(s.h[0].n);
    enum { N = sizeof cases / sizeof *cases };
    uint32_t i, len;

    for (i = 0; i <= N; i++) {
        make_udp(5000, i);
        len = make_udp(4000, i);
        if (i < N) {
            raw_frag(&s, IP_B, IP_A, PROTO_UDP, i, cases[i].a, !cases[i].last, whole + cases[i].a, cases[i].b - cases[i].a);
            raw_frag(&s, IP_B, IP_A, PROTO_UDP, i, cases[i].c, !cases[i].last2, whole + cases[i].c, cases[i].d - cases[i].c);
        } else {                                /* the same place, one byte different */
            piece(&s, i, 1480, 2960, len);
            whole[2959] ^= 1;
            piece(&s, i, 1480, 2960, len);
            whole[2959] ^= 1;
        }
        sim_run(&s, 1);
        EQ(st->ip_frag_overlaps, i + 1);
        EQ(s.h[0].live, idle_bytes);            /* only the slot is taken */
        raw_pieces(&s, PROTO_UDP, i, whole, len, 1480);         /* the honest one, too late */
        sim_run(&s, 1);
        NOTHING(u);
        EQ(s.h[0].live, idle_bytes);
        raw_pieces(&s, PROTO_UDP, 1000 + i, whole, len, 1480);  /* the next one is not affected */
        sim_run(&s, 1);
        CHECK(got_udp(u, 4000, i));
    }
    sim_run(&s, 61000);
    EQ(peer.n, 0);
    frag_idle(&s);
    raw_pieces(&s, PROTO_UDP, 0, whole, make_udp(4000, 1), 1480);       /* the tombstones are gone */
    sim_run(&s, 1);
    CHECK(got_udp(u, 4000, 1));
    n2net_close(u);
    sim_free(&s);
}

/* What no correct sender sends takes no slot and gets no answer. */
static void t_frag_malformed(void)
{
    static const struct { uint32_t proto, off, len; int more; } cases[] = {
        { PROTO_UDP, 0, 0, 1 }, { PROTO_UDP, 80, 0, 1 }, { PROTO_UDP, 80, 0, 0 },       /* nothing in it */
        { PROTO_UDP, 0, 12, 1 }, { PROTO_UDP, 80, 1, 1 }, { PROTO_UDP, 80, 1479, 1 },   /* not a multiple of 8 */
        { PROTO_UDP, 65528, 8, 0 }, { PROTO_UDP, 65528, 7, 0 },                         /* past 65535 */
        { PROTO_ICMP, 65528, 1480, 1 }, { PROTO_UDP, 65512, 4, 0 }, { PROTO_UDP, 64800, 720, 0 },
        { PROTO_TCP, 0, 16, 1 }, { PROTO_TCP, 0, 8, 1 }, { PROTO_TCP, 8, 1000, 1 }, { PROTO_TCP, 8, 12, 0 },
        { 99, 80, 80, 1 },
    };
    struct sim s;
    struct n2net_sock *u = frag_setup(&s, NULL);
    const struct n2net_stats *st = n2net_get_stats(s.h[0].n);
    uint32_t i, d = st->rx_dropped;

    tcp_bytes(whole, 99, SYN, 7, 0, 100, NULL, 0);
    for (i = 0; i < sizeof cases / sizeof *cases; i++) {
        raw_frag(&s, IP_B, IP_A, cases[i].proto, i, cases[i].off, cases[i].more, whole, cases[i].len);
        sim_run(&s, 1);
        frag_idle(&s);
        EQ(st->ip_frag_dropped, i + 1);
        EQ(st->rx_dropped, d + i + 1);
    }
    /* not for us, or before there is an address */
    raw_frag(&s, IP_B, N2NET_IP(10, 0, 0, 77), PROTO_UDP, 1, 0, 1, whole, 80);
    raw_frag(&s, N2NET_LOOPBACK, IP_A, PROTO_UDP, 1, 0, 1, whole, 80);
    sim_run(&s, 1);
    frag_idle(&s);
    n2net_set_static(s.h[0].n, 0, 0, 0, 0);
    raw_frag(&s, IP_B, BROADCAST, PROTO_UDP, 1, 0, 1, whole, 80);
    sim_run(&s, 1);
    frag_idle(&s);
    n2net_dhcp_start(s.h[0].n);         /* now it listens, but not to pieces */
    raw_frag(&s, IP_B, BROADCAST, PROTO_UDP, 1, 0, 1, whole, 80);
    sim_run(&s, 1);
    frag_idle(&s);
    EQ(peer.n, 1);                      /* its own DISCOVER */
    /* the last place there is */
    n2net_set_static(s.h[0].n, IP_A, 0xffffff00u, 0, 0);
    raw_frag(&s, IP_B, IP_A, PROTO_UDP, 1, 65504, 0, whole, 11);
    sim_run(&s, 1);
    EQ(s.h[0].n->frag_cost, 31 + PKT_COST);
    n2net_close(u);
    sim_free(&s);
}

static void t_frag_limits(void)
{
    struct sim s;
    struct n2net_config c;
    struct n2net_sock *u = frag_setup(&s, NULL), *l, *k;
    const struct n2net_stats *st = n2net_get_stats(s.h[0].n);
    const size_t table = FRAG_SLOTS * sizeof(struct frag);
    size_t before;
    uint32_t i, j, len;

    /* one more datagram than there are slots: the oldest makes room (not that in the first slot,
     * which has been used again) */
    len = make_udp(2000, 1);
    piece(&s, 99, 0, 1480, len);
    piece(&s, 0, 0, 1480, len);
    piece(&s, 99, 1480, len, len);
    sim_run(&s, 5);
    CHECK(got_udp(u, 2000, 1));
    for (i = 1; i <= FRAG_SLOTS; i++) {
        piece(&s, i, 0, 1480, len);
        sim_run(&s, 5);
    }
    EQ(st->ip_frag_evicted, 1);
    for (i = 1; i <= FRAG_SLOTS; i++) {
        piece(&s, i, 1480, len, len);
        sim_run(&s, 1);
        CHECK(got_udp(u, 2000, 1));
    }
    frag_idle(&s);

    /* 128 pieces and not one more */
    for (i = 0; i < FRAG_PIECES + 1; i++) raw_frag(&s, IP_B, IP_A, PROTO_UDP, 50, 8 * i, 1, whole, 8);
    sim_run(&s, 1);
    EQ(st->ip_frag_overlaps, 1);
    EQ(s.h[0].n->frag_cost, 0);
    len = make_udp(FRAG_PIECES * 8 - 8, 2);
    raw_pieces(&s, PROTO_UDP, 51, whole, len, 8);
    sim_run(&s, 1);
    CHECK(got_udp(u, FRAG_PIECES * 8 - 8, 2));

    /* A flood from many sources: full first pieces, tiny ones, middles. The limit holds, as the
     * allocator sees it (the header of each block is within PKT_COST), and the rest of the
     * traffic goes on: a connection, whole datagrams, and one in pieces that arrive together. */
    EQ(n2net_open(s.h[0].n, N2NET_STREAM, &l), 0);
    EQ(n2net_bind(l, 0, 99), 0);
    EQ(n2net_listen(l, 4), 0);
    raw_tcp(&s, 99, SYN, 1000, 0, 60000, NULL, 0);
    sim_run(&s, 1);
    EQ(peer.n, 1);
    raw_tcp(&s, 99, ACKF, 1001, get32(peer.f[0] + 38) + 1, 60000, NULL, 0);
    sim_run(&s, 1);
    EQ(n2net_accept(l, &k, NULL, NULL), 0);
    peer.n = 0;
    raw_tcp(&s, 99, ACKF, 1001, k->snd_una, 60000, "x", 1);     /* the ring appears before we count */
    sim_run(&s, 100);
    before = s.h[0].live;
    s.h[0].peak = 0;
    for (i = 0; i < 10000; i++) {
        static const uint32_t lens[] = { 1480, 8, 1480, 720 };
        memset(whole, (int)i, 1480);
        raw_frag(&s, N2NET_IP(192, 168, i >> 8, i), IP_A, i % 5 ? PROTO_UDP : PROTO_ICMP, i * 7, i % 3 * 1480, 1, whole, lens[i % 4]);
        if (i % 100 == 0) {
            uint8_t b[4];
            len = make_udp(4000, i);
            raw_pieces(&s, PROTO_UDP, 1000 + i, whole, len, 1480);
            raw_udp(&s, IP_B, 9, IP_A, 7, (const uint8_t *)"hello", 5);
            raw_tcp(&s, 99, ACKF, 1002 + i / 100, k->snd_una, 60000, "y", 1);
            sim_run(&s, 1);
            CHECK(got_udp(u, 4000, i));
            EQ(n2net_recvfrom(u, b, 4, NULL, NULL), 4);
            EQ(n2net_recvfrom(k, b, 4, NULL, NULL), i ? 1 : 2);
        }
        if (s.h[0].n->frag_cost > s.h[0].n->cfg.ip_frag_bytes) break;
    }
    EQ(i, 10000);
    CHECK(s.h[0].peak <= before + s.h[0].n->cfg.ip_frag_bytes + 2 * 4100);      /* + the whole one, twice */
    CHECK(s.h[0].live > before);
    sim_run(&s, 61000);
    EQ(s.h[0].live, before);
    EQ(s.h[0].n->frag_cost, 0);
    n2net_close(k);
    n2net_close(l);
    n2net_close(u);
    sim_free(&s);

    /* Floods that fill the memory before the slots: long datagrams that never end */
    n2net_default_config(&c);
    for (j = 0; j < 2; j++) {
        c.ip_frag_bytes = j ? 1 : 100000;       /* 1 is raised to 8192 */
        u = frag_setup(&s, &c);
        st = n2net_get_stats(s.h[0].n);
        s.h[0].peak = 0;
        make_udp(1473, 5);
        piece(&s, 200, 0, 1000, 1481);          /* a tombstone: holds nothing, so making room spares it */
        piece(&s, 200, 992, 1481, 1481);
        for (i = 0; i < 3000; i++) {
            raw_frag(&s, IP_B, IP_A, PROTO_UDP, i % 3, i / 3 % 40 * 1480, 1, whole, 1480);
            sim_run(&s, 1);
            CHECK(s.h[0].n->frag_cost <= s.h[0].n->cfg.ip_frag_bytes);
        }
        CHECK(s.h[0].peak <= idle_bytes + s.h[0].n->cfg.ip_frag_bytes);
        CHECK(idle_bytes >= table);
        CHECK(st->ip_frag_evicted > 0);
        raw_pieces(&s, PROTO_UDP, 200, whole, make_udp(1473, 5), 1480);
        sim_run(&s, 1);
        NOTHING(u);
        /* more than the limit all by itself: lost, alone */
        sim_run(&s, 61000);
        frag_idle(&s);
        if (j) {
            i = st->ip_frag_overlaps;
            raw_pieces(&s, PROTO_UDP, 100, whole, make_udp(9000, 1), 1480);
            raw_pieces(&s, PROTO_UDP, 101, whole, make_udp(7000, 2), 1480);
            sim_run(&s, 1);
            EQ(st->ip_frag_overlaps, i + 1);
            CHECK(got_udp(u, 7000, 2));
            NOTHING(u);
        }
        n2net_close(u);
        sim_free(&s);
    }
}

/* n2net_peek: any part of the first datagram, without taking it. */
static void t_peek(void)
{
    struct sim s;
    struct n2net_sock *u = frag_setup(&s, NULL);
    static uint8_t in[65535];
    uint32_t i;

    EQ(n2net_peek(u, 0, in, 10), 0);
    raw_pieces(&s, PROTO_UDP, 1, whole, make_udp(65507, 4), 1480);
    sim_run(&s, 1);
    raw_udp(&s, IP_B, 9, IP_A, 7, in, 0);
    sim_run(&s, 1);
    EQ(n2net_peek(u, 65507, in, 1), 0);
    EQ(n2net_peek(u, 0xffffffffu, in, 1), 0);
    EQ(n2net_peek(u, 65506, in, 4096), 1);
    EQ(in[0], pattern(4, 65506));
    EQ(n2net_peek(u, 4096, in, 4096), 4096);
    for (i = 0; i < 4096; i++) CHECK(in[i] == pattern(4, 4096 + i));
    CHECK(got_udp(u, 65507, 4));
    n2net_close(u);
    sim_free(&s);
}

/* A second opinion on what frag_input() decides: random pieces, most of them quarrelling over the same few
 * bytes, against a model that works byte by byte and shares no code with it. */
#define M_IDS 48
#define M_MAX 66000
struct mpiece { uint32_t off, len, more, key, hl; };     /* key: which of two contents */
struct mslot { int used, dead; uint32_t began, serial, id, n, end, cost; struct mpiece p[FRAG_PIECES]; };
static struct mslot model[FRAG_SLOTS];

static struct mslot *m_oldest(const struct mslot *not, int with_pieces)
{
    struct mslot *m, *best = NULL;
    for (m = model; m < model + FRAG_SLOTS; m++)
        if (m->used && m != not && (!with_pieces || m->n) && (!best || m->serial < best->serial)) best = m;
    return best;
}

/* 1 = it completed the datagram, which is in out[], *len bytes. */
static int m_piece(uint32_t id, struct mpiece k, uint32_t now, uint32_t limit, uint8_t *out, uint32_t *len)
{
    static uint16_t owner[M_MAX];
    static uint32_t serial;
    struct mslot *m, *mine = NULL, *unused = NULL;
    uint32_t i, j, all, hl = 0;

    if (!k.len || (k.more && k.len % 8) || k.off + k.len > 65515) return 0;
    for (m = model; m < model + FRAG_SLOTS; m++) {
        if (m->used && m->id == id) mine = m;
        if (!m->used) unused = m;
    }
    if (!mine) {
        mine = unused ? unused : m_oldest(NULL, 0);
        memset(mine, 0, sizeof *mine);
        mine->used = 1;
        mine->id = id;
        mine->began = now;
        mine->serial = ++serial;
    }
    if (mine->dead) return 0;
    memset(owner, 0, sizeof owner);
    for (i = 0; i < mine->n; i++)
        for (j = 0; j < mine->p[i].len; j++) owner[mine->p[i].off + j] = (uint16_t)(i + 1);
    for (i = 0; i < mine->n; i++) {
        const struct mpiece *o = &mine->p[i];
        if (o->off == k.off && o->len == k.len && o->more == k.more && o->key == k.key) return 0;
    }
    for (j = 0; j < k.len; j++) if (owner[k.off + j]) mine->dead = 1;
    if (!k.more)
        for (j = k.off + k.len; j < M_MAX; j++) if (owner[j]) mine->dead = 1;
    if (mine->end && k.off + k.len > mine->end) mine->dead = 1;
    if (mine->n == FRAG_PIECES) mine->dead = 1;
    while (!mine->dead) {
        for (all = 0, m = model; m < model + FRAG_SLOTS; m++) if (m->used) all += m->cost;
        if (all + k.hl + k.len + PKT_COST <= limit) break;
        m = m_oldest(mine, 1);
        if (!m) mine->dead = 1;
        else m->used = 0;
    }
    if (mine->dead) {
        mine->n = mine->cost = mine->end = 0;
        return 0;
    }
    mine->p[mine->n++] = k;
    mine->cost += k.hl + k.len + PKT_COST;
    if (!k.more) mine->end = k.off + k.len;
    for (j = 0; j < k.len; j++) owner[k.off + j] = (uint16_t)mine->n;
    if (!mine->end) return 0;
    for (j = 0; j < mine->end; j++) {
        if (!owner[j]) return 0;
        out[j] = pattern(mine->p[owner[j] - 1].key, j);
        if (!j) hl = mine->p[owner[j] - 1].hl;
    }
    out[0] = (uint8_t)mine->p[owner[0] - 1].key;        /* instead of the header, whose it is */
    *len = mine->end;
    mine->used = 0;
    return hl + mine->end <= 65535;
}

static void m_expire(uint32_t now, uint32_t age)
{
    uint32_t j;
    for (j = 0; j < FRAG_SLOTS; j++)
        if (model[j].used && now - model[j].began >= age) model[j].used = 0;
}

static void t_frag_model(void)
{
    static uint8_t out[M_MAX], d[M_MAX], in[65535];
    struct sim s;
    struct n2net_config c;
    struct n2net_sock *u;
    struct n2net *n;
    const struct n2net_stats *st;
    uint32_t round, i, j, len = 0, whole_ones = 0, delivered = 0, longest = 0, turn = 0, open;

    n2net_default_config(&c);
    for (round = 0; round < 6; round++) {
        uint32_t ids = round % 2 ? M_IDS : 6, span = round < 2 ? 5 : round < 4 ? 12 : 0x2000, rounds = quick ? 6000 : 40000;
        c.ip_frag_bytes = round == 2 || round >= 4 ? 196608 : 8192;
        u = frag_setup(&s, &c);
        n = s.h[0].n;
        st = n2net_get_stats(n);
        memset(model, 0, sizeof model);
        s.rng = 1000 + round;
        for (i = 0; i < rounds && !failures; i++) {
            struct mpiece k;
            uint32_t id = rnd(&s) % ids, before = st->ip_reassembled, r, ulen;
            k.key = rnd(&s) % 40 == 0;
            k.off = rnd(&s) % span * 8;
            k.len = rnd(&s) % 30 ? 8 * (1 + rnd(&s) % (span > 12 ? 180 : 3)) : rnd(&s) % 40;
            k.more = rnd(&s) % 6 != 0;
            if (span > 12 && rnd(&s) % 2) {     /* or nothing so long would ever be whole */
                k.off = turn++ * 7 % 46 * 1440;
                k.len = 1440;
                k.more = k.off < 45 * 1440;
                if (!k.more) k.len = 715;
                id = M_IDS;
            }
            if (!k.off) k.more = 1;             /* or it is no piece, but a whole datagram */
            raw_opts = rnd(&s) % 8 ? 0 : 4 * (rnd(&s) % 6);
            for (j = 0; j < k.len; j++) d[j] = pattern(k.key, k.off + j);
            ulen = k.key ? 40 : span > 12 ? 65515 : 24;
            if (k.off == 0 && k.len >= 8) {     /* no checksum; what is beyond the length does not count */
                put16(d, 9);
                put16(d + 2, 7);
                put16(d + 4, ulen);
                put16(d + 6, 0);
            }
            k.hl = 20 + raw_opts;
            /* at one and the same moment, sim_step gives frames before it runs the timers */
            m_expire(s.now, FRAG_TIMEOUT_MS + 1);
            r = (uint32_t)m_piece(id, k, s.now, n->cfg.ip_frag_bytes, out, &len);
            m_expire(s.now, FRAG_TIMEOUT_MS);
            raw_frag(&s, IP_B, IP_A, PROTO_UDP, id, k.off, (int)k.more, d, k.len);
            sim_run(&s, 1);
            whole_ones += r;
            if (r) {                            /* the first piece says how long it is */
                ulen = out[0] ? 40 : span > 12 ? 65515 : 24;
                if (ulen <= len) {
                    delivered++;
                    longest = max32(longest, ulen);
                    EQ(n2net_recvfrom(u, in, sizeof in, NULL, NULL), ulen - 8);
                    EQ(memcmp(in, out + 8, ulen - 8), 0);
                }
            }
            NOTHING(u);
            EQ(st->ip_reassembled - before, r);
            for (open = j = 0; j < FRAG_SLOTS; j++) {
                const struct frag *f = &n->frag[j];
                uint32_t m, found = 0;
                if (f->state == FRAG_FREE) continue;
                open++;
                for (m = 0; m < FRAG_SLOTS; m++)
                    if (model[m].used && model[m].id == f->id)
                        found = model[m].dead == (f->state == FRAG_DEAD) && model[m].n == f->count &&
                                model[m].cost == f->cost && model[m].end == f->end;
                CHECK(found);
            }
            for (j = 0; j < FRAG_SLOTS; j++) open -= (uint32_t)model[j].used;
            EQ(open, 0);
            if (rnd(&s) % 500 == 0) sim_run(&s, rnd(&s) % 40000);
        }
        if (failures) printf("  round %u, piece %u\n", round, i);
        raw_opts = 0;
        n2net_close(u);
        sim_free(&s);
    }
    CHECK(whole_ones > 100 && delivered > 100 && longest == 65515);
    if (!quick) printf("  %u datagrams became whole\n", whole_ones);
}

/* Connections through a router with a small MTU: everything arrives in pieces. */
static void t_frag_transfers(void)
{
    static const unsigned mtu[] = { 576, 68 }, loss[] = { 0, 10, 50, 100 };
    static const unsigned pieces[][2] = { { 576, 1 }, { 576, 10 }, { 576, 30 }, { 68, 1 } };
    struct n2net_stats st;
    unsigned i, j;

    for (i = 0; i < 2; i++) {
        for (j = 0; j < 4; j++) {
            struct link_cfg l = { 0 };
            uint32_t size = quick ? 200000 : 1u << 20;
            l.mtu = mtu[i];
            l.loss = loss[j];
            l.delay_ms = 5;
            CHECK(transfer(400 + 10 * i + j, &l, NULL, size, size, 0, &st));
            CHECK(st.ip_reassembled >= size / 1460);        /* every full segment came in pieces */
            if (!loss[j]) EQ(st.tcp_retransmits + st.ip_frag_dropped, 0);
            l.dup = 50;
            l.reorder = 200;
            l.jitter_ms = 30;
            l.corrupt = loss[j] / 2;
            CHECK(transfer(500 + 10 * i + j, &l, NULL, size / 2, size / 2, 0, &st));
            CHECK(st.ip_reassembled >= size / 2 / 1460);
            EQ(st.ip_frag_overlaps, 0);
        }
    }
    for (i = 0; i < 4; i++) {           /* datagrams that never become whole */
        struct link_cfg l = { 0 };
        l.mtu = pieces[i][0];
        l.piece_loss = pieces[i][1];
        l.delay_ms = 5;
        CHECK(transfer(600 + i, &l, NULL, 500000, 500000, 0, &st));
        CHECK(st.ip_frag_timeouts > 0);
    }
}

/* The same seed gives the same frames at the same times, whatever the link does. */
static void t_deterministic(void)
{
    unsigned i, k;
    for (i = 0; i < 4; i++) {
        uint64_t h[2] = { 1, 1 };
        struct link_cfg l = { 0 };
        l.loss = l.dup = l.reorder = i ? 40 : 0;
        l.jitter_ms = 30;
        l.delay_ms = 5;
        l.mtu = i == 2 ? 576 : i == 3 ? 68 : 0;
        silent = 1;
        for (k = 0; k < 2; k++) {
            trace = &h[k];
            CHECK(transfer(700 + i, &l, NULL, 200000, 100000, i == 3 ? 20 : 0, NULL));
        }
        trace = NULL;
        silent = 0;
        CHECK(h[0] != 1 && h[0] == h[1]);
    }
}

/* ================================================================ DHCP and DNS */

struct dhcpd { int offers, requests, nak_next, silent; uint32_t last_dst, lease; };
static struct dhcpd dhcpd;

static void dhcp_tap(struct sim *s, const uint8_t *f, uint32_t len)
{
    const uint8_t *m = f + 42, *o = m + 240;
    uint8_t r[300], *w = r + 240;
    uint32_t type = 0, want = 0;

    if (get16(f + 12) == ETYPE_ARP) {
        peer_tap(s, f, len);
        return;
    }
    if (f[23] != PROTO_UDP || get16(f + 36) != 67) return;
    EQ(n2n_fold(n2n_sum(0, f + 14, 20)), 0);
    while (*o != 255) {
        if (o[0] == 53) type = o[2];
        if (o[0] == 50) want = get32(o + 2);
        o += 2 + o[1];
        CHECK(o < f + len);
    }
    if (type == 1) dhcpd.offers++;
    if (type == 3) dhcpd.requests++;
    dhcpd.last_dst = get32(f + 30);
    if (dhcpd.silent) return;
    memset(r, 0, sizeof r);
    memcpy(r, m, 240);
    r[0] = 2;
    put32(r + 16, type == 1 ? N2NET_IP(10, 0, 0, 1) : want ? want : get32(m + 12));
    *w++ = 53;
    *w++ = 1;
    *w++ = type == 1 ? 2 : dhcpd.nak_next ? 6 : 5;
    if (type == 3) dhcpd.nak_next = 0;
#define O32(c, v) do { *w++ = c; *w++ = 4; put32(w, v); w += 4; } while (0)
    O32(54, IP_B);
    O32(51, dhcpd.lease);
    O32(1, 0xffffff00u);
    O32(3, IP_B);
    O32(6, N2NET_IP(10, 0, 0, 3));
    *w = 255;
    raw_udp(s, IP_B, 67, get32(f + 26) ? get32(f + 26) : BROADCAST, 68, r, sizeof r);
}

static void t_dhcp(void)
{
    struct sim s;
    struct n2net *n;
    struct n2net_ifinfo f;
    uint32_t t;

    memset(&dhcpd, 0, sizeof dhcpd);
    memset(&peer, 0, sizeof peer);
    sim_init(&s, 5, NULL);
    sim_host(&s, 0, NULL);
    s.tap = dhcp_tap;
    s.tap_ctx = &peer;
    n = s.h[0].n;
    dhcpd.lease = 3600;
    dhcpd.silent = 1;
    n2net_dhcp_start(n);
    sim_run(&s, 30000);
    EQ(dhcpd.offers, 4);                        /* 0, 4, 12, 28 s */
    n2net_get_ifinfo(n, &f);
    EQ(f.state, N2NET_DHCP_RUNNING);
    dhcpd.silent = 0;
    dhcpd.nak_next = 1;                         /* first request refused: starts over */
    sim_run(&s, 60000);
    n2net_get_ifinfo(n, &f);
    EQ(f.state, N2NET_UP);
    EQ(f.ip, IP_A);
    EQ(f.mask, 0xffffff00u);
    EQ(f.gateway, IP_B);
    EQ(f.dns, N2NET_IP(10, 0, 0, 3));
    EQ(dhcpd.requests, 2);
    /* renewal at T1, by unicast */
    sim_run(&s, 1800000);
    EQ(dhcpd.requests, 3);
    EQ(dhcpd.last_dst, IP_B);
    /* the server vanishes: unicast, then broadcast from T2 on, then no address */
    dhcpd.silent = 1;
    sim_run(&s, 1900000);
    CHECK(dhcpd.requests > 3);
    EQ(dhcpd.last_dst, IP_B);
    sim_run(&s, 1400000);
    EQ(dhcpd.last_dst, BROADCAST);
    n2net_get_ifinfo(n, &f);
    EQ(f.ip, IP_A);
    t = s.now;
    while (f.ip && sim_step(&s, t + 1000000)) n2net_get_ifinfo(n, &f);
    EQ(f.ip, 0);
    dhcpd.silent = 0;
    sim_run(&s, 70000);
    n2net_get_ifinfo(n, &f);
    EQ(f.state, N2NET_UP);
    dhcpd.lease = 0xffffffffu;                  /* for ever: nothing left to do */
    n2net_dhcp_start(n);
    sim_run(&s, 400000);
    n2net_get_ifinfo(n, &f);
    EQ(f.state, N2NET_UP);
    EQ(n2net_next_timeout(n), N2NET_NEVER);
    sim_free(&s);
}

static int dns_mode, dns_asked;

static void dns_tap(struct sim *s, const uint8_t *f, uint32_t len)
{
    const uint8_t *m = f + 42;
    uint8_t r[512];
    uint32_t q = len - 42, at;

    if (get16(f + 12) == ETYPE_ARP || f[23] != PROTO_UDP || get16(f + 36) != 53) {
        peer_tap(s, f, len);
        return;
    }
    dns_asked++;
    if (dns_mode == 0) return;
    memset(r, 0, sizeof r);
    memcpy(r, m, q);
    r[2] = 0x81;
    r[3] = dns_mode == 3 ? 0x83 : 0x80;
    at = q;
    if (dns_mode == 1) {        /* the address first, then the alias that leads to it */
        put16(r + 6, 3);
        memcpy(r + at, "\4real\300\20\0\1\0\1\0\0\0\1\0\4\1\2\3\4", 21);
        at += 21;
        memcpy(r + at, "\300\14\0\5\0\1\0\0\0\1\0\7\4REAL\300\20", 19);
        at += 19;
        memcpy(r + at, "\5other\0\0\1\0\1\0\0\0\1\0\4\11\11\11\11", 21);
        at += 21;
    }
    if (dns_mode == 2) {        /* a name that points to itself */
        put16(r + 6, 1);
        put16(r + at, 0xc000 | at);
        at += 40;
    }
    if (dns_mode == 5) r[2] |= 2;       /* cut short: the address did not fit */
    if (dns_mode == 4) {        /* wrong identifier: must be ignored */
        r[0] ^= 1;
        put16(r + 6, 1);
    }
    raw_udp(s, IP_B, 53, IP_A, get16(f + 34), r, at);
}

static void t_dns(void)
{
    struct sim s;
    struct n2net *n;
    struct n2net_sock *a = peer_setup(&s, NULL);
    uint32_t ip = 0;
    int id, i;
    char longname[300];

    n2net_close(a);
    s.tap = dns_tap;
    n = s.h[0].n;
    dns_asked = 0;
    for (i = 0; i < 6; i++) {
        static const int want[] = { N2NET_ETIMEDOUT, 0, N2NET_ENOENT, N2NET_ENOENT, N2NET_ETIMEDOUT, N2NET_ECONNREFUSED };
        dns_mode = i;
        id = n2net_dns_start(n, "Www.Example");
        EQ(n2net_dns_result(n, id, &ip), N2NET_EAGAIN);
        sim_run(&s, 60000);
        EQ(n2net_dns_result(n, id, &ip), want[i]);
        if (i == 1) EQ(ip, N2NET_IP(1, 2, 3, 4));
    }
    EQ(dns_asked, 4 + 1 + 1 + 1 + 4 + 1);
    id = n2net_dns_start(n, "192.168.1.20");
    EQ(n2net_dns_result(n, id, &ip), 0);
    EQ(ip, N2NET_IP(192, 168, 1, 20));
    id = n2net_dns_start(n, "localhost");
    EQ(n2net_dns_result(n, id, &ip), 0);
    EQ(ip, N2NET_LOOPBACK);
    EQ(n2net_dns_start(n, ""), N2NET_EINVAL);
    EQ(n2net_dns_start(n, "a..b"), N2NET_EINVAL);
    memset(longname, 'a', sizeof longname);
    longname[64] = 0;
    EQ(n2net_dns_start(n, longname), N2NET_EINVAL);
    longname[64] = 'a';
    for (i = 50; i < 299; i += 50) longname[i] = '.';
    longname[299] = 0;
    EQ(n2net_dns_start(n, longname), N2NET_EINVAL);
    sim_free(&s);
}

/* The resolver believes who knows its port and its identifier, 32 random bits. A piece needs only the 16 of the
 * IP header, which are often a counter: whoever plants the end of an answer first would choose the address. An
 * answer of the size we ask for (512 bytes) comes in pieces from no real network, so none is taken. */
static void t_dns_pieces(void)
{
    struct sim s;
    struct n2net_sock *a = peer_setup(&s, NULL), *u;
    struct n2net *n = s.h[0].n;
    uint8_t r[100], real[120], forged[120], in[100];
    const uint8_t *m = peer.f[0] + 42;
    uint32_t ip = 0, len, q, port, ttl;
    int id;

    n2net_close(a);
    id = n2net_dns_start(n, "www.example");
    sim_run(&s, 1);
    EQ(peer.n, 1);
    q = peer.len[0] - 42;                       /* 12 + 13 + 4 */
    EQ(q, 29);
    port = get16(peer.f[0] + 34);
    memcpy(r, m, q);
    r[2] = 0x81;
    r[3] = 0x80;
    put16(r + 6, 1);
    memcpy(r + q, "\300\14\0\1\0\1\0\0\1\0\0\4\1\2\3\4", 16);
    len = udp_bytes(real, IP_B, 53, IP_A, port, r, q + 16);
    /* cut at 40: the alias, type and class stay in front; the time to live and the address are behind */
    memcpy(forged, real, len);
    memset(forged + len - 4, 6, 4);
    for (ttl = 0; ttl < 65536; ttl++) {         /* what the forger can do without knowing anything secret */
        put16(forged + 44, ttl);
        if (n2n_fold(n2n_sum(n2n_pseudo(IP_B, IP_A, PROTO_UDP, len), forged, len)) == 0) break;
    }
    CHECK(ttl < 65536);
    raw_frag(&s, IP_B, IP_A, PROTO_UDP, 77, 40, 0, forged + 40, len - 40);
    raw_pieces(&s, PROTO_UDP, 77, real, len, 40);
    sim_run(&s, 1);
    EQ(n2net_dns_result(n, id, &ip), N2NET_EAGAIN);
    raw_ip(&s, IP_B, IP_A, PROTO_UDP, real, len);
    sim_run(&s, 1);
    EQ(n2net_dns_result(n, id, &ip), 0);
    EQ(ip, N2NET_IP(1, 2, 3, 4));
    /* a program that asks by itself knows what it asked for */
    EQ(n2net_open(n, N2NET_DGRAM, &u), 0);
    EQ(n2net_bind(u, 0, 7), 0);
    len = udp_bytes(real, IP_B, 53, IP_A, 7, r, 45);
    raw_pieces(&s, PROTO_UDP, 78, real, len, 40);
    sim_run(&s, 1);
    EQ(n2net_recvfrom(u, in, sizeof in, NULL, NULL), 45);
    n2net_close(u);
    sim_free(&s);
}

static void t_arp(void)
{
    struct sim s;
    struct n2net_sock *a = peer_setup(&s, NULL), *u;
    uint32_t i;
    n2net_close(a);
    EQ(n2net_open(s.h[0].n, N2NET_DGRAM, &u), 0);
    /* many more neighbours than entries, and a queue that keeps the last packets */
    for (i = 10; i < 60; i++) EQ(n2net_sendto(u, "x", 1, N2NET_IP(10, 0, 0, i), 9), 1);
    for (i = 0; i < 9; i++) EQ(n2net_sendto(u, "0123456789" + i, 1, N2NET_IP(10, 0, 0, 100), 9), 1);
    sim_run(&s, 10);
    CHECK(peer.n >= 4);
    EQ(peer.f[peer.n - 1][42], '8');
    EQ(peer.f[peer.n - 4][42], '5');
    peer.n = 0;
    peer.mute_arp = 1;
    EQ(n2net_sendto(u, "x", 1, N2NET_IP(10, 0, 0, 100), 9), 1);         /* cached */
    sim_run(&s, 10);
    EQ(peer.n, 1);
    sim_run(&s, 400000);                                                /* forgotten */
    EQ(n2net_sendto(u, "x", 1, N2NET_IP(10, 0, 0, 100), 9), 1);
    sim_run(&s, 10000);
    EQ(peer.n, 1);
    n2net_close(u);
    sim_free(&s);
}

static void t_address_change(void)
{
    struct sim s;
    struct n2net_sock *a, *b;
    char c;
    sim_two(&s, 3, NULL, NULL);
    CHECK(make_pair(&s, 80, &a, &b, 10000));
    n2net_set_static(s.h[0].n, N2NET_IP(10, 0, 0, 7), 0xffffff00u, 0, 0);
    EQ(n2net_recvfrom(a, &c, 1, NULL, NULL), N2NET_ECONNRESET);
    n2net_close(a);
    n2net_close(b);
    sim_free(&s);
}

/* ================================================================ bench */

static int by_value(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static void bench_fragments(uint32_t size, uint32_t piece, unsigned loss)
{
    enum { COUNT = 200 };
    static uint8_t d[65535], data[65535], in[65535];
    struct link_cfg l = { 0 };
    struct sim s;
    struct n2net_sock *a = peer_setup(&s, NULL), *u;
    uint32_t i, got = 0;

    n2net_close(a);
    EQ(n2net_open(s.h[0].n, N2NET_DGRAM, &u), 0);
    EQ(n2net_bind(u, 0, 7), 0);
    l.loss = loss;
    l.delay_ms = 1;
    s.link = l;
    for (i = 0; i < size; i++) data[i] = pattern(size, i);
    udp_bytes(d, IP_B, 9, IP_A, 7, data, size);
    for (i = 0; i < COUNT; i++) {
        raw_pieces(&s, PROTO_UDP, i, d, 8 + size, piece);
        sim_run(&s, 10);
        while (n2net_recvfrom(u, in, sizeof in, NULL, NULL) == (int)size) got += memcmp(in, data, size) == 0;
    }
    printf("  UDP %5u bytes in pieces of %4u, loss %4.1f%% of the pieces: %3u of %u datagrams delivered\n", size, piece,
           loss / 10.0, got, COUNT);
    n2net_close(u);
    sim_free(&s);
}

static void bench(unsigned seeds)
{
    static const unsigned rtts[] = { 10, 40, 100 }, loss[] = { 0, 1, 10, 30, 50, 100 };
    struct n2net_stats st;
    uint64_t hash = 0xcbf29ce484222325u;
    unsigned i, j, k;

    test_name = "bench";
    silent = 1;
    printf("1 MiB one way, median of %u seeds (quartiles); counters: mean of the sender\n", seeds);
    printf("  RTT ms  loss %%    time s                  KB/s  retransmits   fast  timeouts\n");
    for (i = 0; i < sizeof rtts / sizeof *rtts; i++) {
        for (j = 0; j < sizeof loss / sizeof *loss; j++) {
            struct link_cfg l = { 0 };
            uint32_t *ms = malloc(seeds * sizeof *ms), rx = 0, fast = 0, to = 0;
            l.loss = loss[j];
            l.delay_ms = rtts[i] / 2;
            for (k = 0; k < seeds; k++) {
                CHECK(transfer(9000 + k, &l, NULL, 1u << 20, 0, 0, &st));
                ms[k] = took;
                rx += st.tcp_retransmits;
                fast += st.tcp_fast_retransmits;
                to += st.tcp_timeouts;
            }
            qsort(ms, seeds, sizeof *ms, by_value);
            printf("  %6u  %6.1f  %7.2f (%6.2f..%6.2f)  %6.0f  %11.1f  %5.1f  %8.1f\n", rtts[i], loss[j] / 10.0,
                   (ms[(seeds - 1) / 2] + ms[seeds / 2]) / 2000.0, ms[seeds / 4] / 1000.0, ms[seeds * 3 / 4] / 1000.0,
                   (1u << 20) / 1024.0 / ((ms[(seeds - 1) / 2] + ms[seeds / 2]) / 2000.0), rx / (double)seeds,
                   fast / (double)seeds, to / (double)seeds);
            free(ms);
        }
    }
    trace = &hash;
    for (i = 0; i < 2; i++) {
        struct link_cfg l = { 0 };
        l.delay_ms = 5 + 15 * i;
        CHECK(transfer(1 + i, &l, NULL, 1u << 20, i << 20, 0, &st));
    }
    trace = NULL;
    printf("every frame of two clean transfers, hashed: %016llx\n", (unsigned long long)hash);
    bench_fragments(1000, 1480, 0);
    bench_fragments(1473, 1480, 0);
    bench_fragments(4000, 1480, 0);
    bench_fragments(4000, 1480, 30);
    bench_fragments(65507, 1480, 0);
    bench_fragments(65507, 552, 0);
}

/* ================================================================ random */

/* How often a segment may have to be sent through a router with a small MTU, so that a correct stack loses a
 * connection of this many bytes less than once in 100000. One copy counts if the packet passes the link, every piece
 * finds memory, so do the table and the whole datagram, and the ACK (never cut) comes back:
 *     (1 - loss) (1 - corrupt) (1 - no_memory)^(pieces + 2)  x  (1 - loss) (1 - corrupt)
 * With an MTU of 68 a full segment has 31 pieces, and for a receiver that takes a block for each, 2 % without memory
 * alone makes that 1/0.98^33 = 1.9 copies on average. Thirteen, what tcp_retries allows by default, is then too few:
 * with 19 % of loss besides, one connection in three ends (docs/reviews/net-reassembly.md). */
static uint32_t copies_needed(const struct link_cfg *l, unsigned no_memory, uint32_t bytes)
{
    double pass = (1 - l->loss / 1000.0) * (1 - l->corrupt / 1000.0), good = pass * pass, lost;
    uint32_t max = (l->mtu - 20) / 8 * 8, i, n;

    for (i = 0; i < (1480 + max - 1) / max + 2; i++) good *= 1 - no_memory / 1000.0;
    lost = bytes / 512.0 + 4;           /* segments, if they are small */
    for (n = 0; lost > 1e-5; n++) lost *= 1 - good;
    return n;
}

static void random_mode(uint64_t seed, unsigned count)
{
    struct sim r;
    unsigned i, no_memory;
    test_name = "random";
    sim_init(&r, seed, NULL);
    for (i = 0; i < count; i++) {
        struct link_cfg l = { 0 };
        struct n2net_config c;
        uint64_t sub = seed * 1000003 + i;
        uint32_t ab, ba;
        l.loss = rnd(&r) % 201;
        l.dup = rnd(&r) % 100;
        l.reorder = rnd(&r) % 500;
        l.corrupt = rnd(&r) % 100;
        l.delay_ms = rnd(&r) % 100;
        l.jitter_ms = rnd(&r) % 200;
        if (rnd(&r) % 3 == 0) {
            l.kbps = 200 + rnd(&r) % 20000;
            l.queue = 5 + rnd(&r) % 50;
        }
        n2net_default_config(&c);
        c.tcp_rcvbuf = 2048 + rnd(&r) % 63000;
        c.tcp_sndbuf = 2048 + rnd(&r) % 63000;
        c.tcp_delack_ms = rnd(&r) % 200;
        ab = rnd(&r) % 300000;
        ba = rnd(&r) % 300000;
        no_memory = rnd(&r) % 4 ? 0 : 20;
        if (!transfer(sub, &l, &c, ab, ba, no_memory, NULL)) {
            /* seven SYNs in a row, or thirteen copies of a segment, can get lost: not at these rates twice */
            printf("not ok random: case %u of seed %lu (loss %u reorder %u kbps %u)\n", i, (unsigned long)seed,
                   l.loss, l.reorder, l.kbps);
            failures++;
        }
        l.mtu = i % 4 == 1 ? 576 : i % 16 == 3 ? 68 : 0;
        if (l.mtu) {            /* and the same once more, in pieces */
            uint32_t copies = copies_needed(&l, no_memory, ab + ba);
            CHECK(copies <= 61);                        /* tcp_retries goes up to 60 */
            if (l.mtu == 68 && no_memory) c.tcp_retries = max32(c.tcp_retries, copies - 1);
            if (!transfer(sub, &l, &c, ab, ba, no_memory, NULL)) {
                printf("not ok random: case %u of seed %lu in pieces (loss %u reorder %u corrupt %u kbps %u mtu %u no_memory %u"
                       " retries %u)\n", i, (unsigned long)seed, l.loss, l.reorder, l.corrupt, l.kbps, l.mtu, no_memory,
                       c.tcp_retries);
                failures++;
            }
        }
        close_case(sub, l.loss, (int)(rnd(&r) % 2), (int)(rnd(&r) % 3), rnd(&r) % 400, rnd(&r) % 400, (int)(rnd(&r) % 2));
        if (i % 50 == 49) printf("  random: %u done, %d failures\n", i + 1, failures);
    }
    /* The retry in transfer() must stay the exception: well below 1 % is expected. */
    CHECK((unsigned)half_open <= 2 + count / 200);
    checks += (int)count;
}

int main(int argc, char **argv)
{
    static const struct { const char *name; void (*fn)(void); } tests[] = {
#define T(n) { #n, t_##n }
        T(refused_and_errors), T(listen_accept), T(eof_epipe_poll), T(loopback), T(udp_ping), T(arp),
        T(rto_backoff), T(fast_retransmit), T(limited_transmit), T(segments_in), T(data_after_fin), T(blind_attacks), T(ack_war), T(blind_ack), T(syn_flood), T(simultaneous),
        T(reset_every_state), T(nagle_sws), T(fin_and_window), T(icmp_and_garbage), T(zero_window), T(dead_peer),
        T(big_echo), T(frag_orders), T(frag_mixed), T(frag_timeout),
        T(frag_consumers), T(frag_no_memory), T(frag_overlap), T(frag_malformed), T(frag_limits), T(peek), T(frag_model),
        T(frag_transfers),
        T(deterministic), T(time_wait_reuse), T(time_wait_limit), T(address_change), T(dhcp), T(dns), T(dns_pieces), T(close_orders), T(bulk_configs),
        T(bulk_no_memory), T(bulk_one_way), T(bulk),
    };
    unsigned i;

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc == 4 && strcmp(argv[1], "random") == 0) {
        random_mode(strtoull(argv[2], NULL, 0), (unsigned)atoi(argv[3]));
    } else if (argc >= 2 && strcmp(argv[1], "bench") == 0) {
        bench(argc > 2 && atoi(argv[2]) > 0 ? (unsigned)atoi(argv[2]) : 20);
    } else {
        quick = argc > 1 && strcmp(argv[1], "quick") == 0;
        for (i = 0; i < sizeof tests / sizeof *tests; i++) {
            int before = failures;
            if (argc > 1 && !quick && strcmp(argv[1], tests[i].name) != 0) continue;
            test_name = tests[i].name;
            tests[i].fn();
            if (failures == before) printf("ok %s\n", test_name);
        }
    }
    printf("n2net tests: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
