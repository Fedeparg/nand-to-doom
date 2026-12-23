/* n2net on a Linux TAP interface, for interoperability tests (interop.py).
 *   tap FD LOSS SERVICE...        FD is an open TAP descriptor; LOSS per 1000 frames, both ways
 * The stack is 10.9.0.2/24, the kernel 10.9.0.1. Services:
 *   echo PORT           TCP server: sends back what it gets until EOF
 *   source PORT N       TCP server: sends N pattern bytes to whoever connects, then closes
 *   sink PORT           TCP server: checks pattern bytes until EOF, answers "COUNT ok|bad\n"
 *   udpecho PORT
 *   udpsum PORT         answers a datagram of any size with "LENGTH SUM-OF-ITS-BYTES"
 *   get PORT            connects to the kernel, reads to EOF, prints "get COUNT ok|bad"
 *   put PORT N          connects, sends N pattern bytes, half-closes, waits for EOF, prints "put done"
 *   ping                prints "ping rtt"
 *   udpask PORT TEXT    sends TEXT, prints the reply
 *   refused PORT        prints the error of a connection attempt */
#define _POSIX_C_SOURCE 200809L
#include "../n2net.h"
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define KERNEL N2NET_IP(10, 9, 0, 1)
#define NCONN 64
#define FOREVER 0xffffffffu

enum { ECHO, SOURCE, SINK, UDPECHO, UDPSUM, GET, PUT, PING, UDPASK, REFUSED };
static const char *const names[] = { "echo", "source", "sink", "udpecho", "udpsum", "get", "put", "ping", "udpask", "refused" };

struct conn {
    struct n2net_sock *s;
    int kind, listener, id;
    uint32_t n, tx, rx, held, sent;
    int bad, eof, shut, up;
    const char *text;
    char b[8192];
};
static struct conn conns[NCONN];
static struct n2net *net;
static int fd;
static unsigned loss, rng = 12345;

static int lose(void)
{
    rng = rng * 1103515245u + 12345;
    return rng / 65536 % 1000 < loss;
}
static void tx(void *c, const void *f, uint32_t len)
{
    (void)c;
    if (!lose() && write(fd, f, len) < 0) perror("tap write");
}
static uint32_t now(void *c)
{
    struct timespec t;
    (void)c;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)t.tv_sec * 1000u + (uint32_t)(t.tv_nsec / 1000000);
}
static void *get_mem(void *c, uint32_t n)
{
    (void)c;
    return malloc(n);
}
static void put_mem(void *c, void *p)
{
    (void)c;
    free(p);
}
static uint32_t rnd(void *c)
{
    (void)c;
    return (uint32_t)rand() ^ (uint32_t)rand() << 9;
}
static void woken(void *c, struct n2net_sock *s)
{
    (void)c;
    (void)s;
}

static char pattern(uint32_t i) { return (char)((i * 2654435761u) >> 23); }     /* same in interop.py */

static struct conn *new_conn(int kind)
{
    int i;
    for (i = 0; i < NCONN; i++) {
        if (conns[i].kind >= 0) continue;
        memset(&conns[i], 0, sizeof conns[i]);
        conns[i].kind = kind;
        return &conns[i];
    }
    fprintf(stderr, "too many connections\n");
    exit(2);
}

static void finish(struct conn *c)
{
    if (c->s) n2net_close(c->s);
    c->kind = -1;
}

static int fatal(struct conn *c, int r)
{
    if (r >= 0 || r == N2NET_EAGAIN) return 0;
    printf("%s error %d after %u/%u\n", names[c->kind], r, c->tx, c->rx);
    finish(c);
    return 1;
}

/* Returns 1 if something moved. */
static int run(struct conn *c)
{
    int r, i, any = 0;
    uint32_t ip, rtt;
    uint16_t port;

    if (c->listener) {
        struct n2net_sock *s;
        while (n2net_accept(c->s, &s, NULL, NULL) == 0) {
            struct conn *k = new_conn(c->kind);
            k->s = s;
            k->n = c->n;
            k->up = 1;
            any = 1;
        }
        return any;
    }
    if (c->kind == PING) {
        r = n2net_ping_result(net, c->id, &rtt);
        if (r == N2NET_EAGAIN) return 0;
        printf("ping %s\n", r == 0 ? "ok" : "failed");
        c->kind = -1;
        return 1;
    }
    if (c->kind == UDPECHO) {
        while ((r = n2net_recvfrom(c->s, c->b, sizeof c->b, &ip, &port)) >= 0) n2net_sendto(c->s, c->b, (uint32_t)r, ip, port);
        return 0;
    }
    if (c->kind == UDPSUM) {
        static uint8_t d[65535];
        while ((r = n2net_recvfrom(c->s, d, sizeof d, &ip, &port)) >= 0) {
            uint32_t sum = 0;
            for (i = 0; i < r; i++) sum += d[i];
            r = snprintf(c->b, sizeof c->b, "%d %u", r, sum);
            n2net_sendto(c->s, c->b, (uint32_t)r, ip, port);
        }
        return 0;
    }
    if (c->kind == UDPASK) {
        r = n2net_recvfrom(c->s, c->b, sizeof c->b, NULL, NULL);
        if (r == N2NET_EAGAIN) return 0;
        printf("udpask %.*s\n", r < 0 ? 0 : r, c->b);
        finish(c);
        return 1;
    }
    if (!c->up) {
        r = n2net_connect(c->s, KERNEL, (uint16_t)c->n);
        if (r == N2NET_EAGAIN) return 0;
        if (c->kind == REFUSED) {
            printf("refused %d\n", r);
            finish(c);
            return 1;
        }
        if (fatal(c, r)) return 1;
        c->up = 1;
        c->n = c->sent;                         /* for put: how much */
    }
    if (c->kind == SOURCE || c->kind == PUT) {
        while (c->tx < c->n) {
            uint32_t k = c->n - c->tx < sizeof c->b ? c->n - c->tx : (uint32_t)sizeof c->b;
            for (i = 0; i < (int)k; i++) c->b[i] = pattern(c->tx + (uint32_t)i);
            r = n2net_send(c->s, c->b, k);
            if (fatal(c, r)) return 1;
            if (r < 0) return any;
            c->tx += (uint32_t)r;
            any = 1;
        }
        if (!c->shut) n2net_shutdown(c->s, N2NET_SHUT_WR);
        c->shut = 1;
        r = n2net_recvfrom(c->s, c->b, sizeof c->b, NULL, NULL);
        if (fatal(c, r)) return 1;
        if (r != 0) return any;
        if (c->kind == PUT) printf("put done\n");
        finish(c);
        return 1;
    }
    /* readers */
    for (;;) {
        if (c->kind == ECHO && c->held) {
            r = n2net_send(c->s, c->b + c->sent, c->held);
            if (fatal(c, r)) return 1;
            if (r < 0) return any;
            c->sent += (uint32_t)r;
            c->held -= (uint32_t)r;
            any = 1;
            continue;
        }
        r = n2net_recvfrom(c->s, c->b, sizeof c->b, NULL, NULL);
        if (fatal(c, r)) return 1;
        if (r < 0) return any;
        any = 1;
        if (r == 0) break;
        c->sent = 0;
        c->held = (uint32_t)r;
        if (c->kind != ECHO)
            for (i = 0; i < r; i++) c->bad |= c->b[i] != pattern(c->rx + (uint32_t)i);
        c->rx += (uint32_t)r;
    }
    if (c->kind == SINK) {
        r = snprintf(c->b, sizeof c->b, "%u %s\n", c->rx, c->bad ? "bad" : "ok");
        n2net_send(c->s, c->b, (uint32_t)r);
    }
    if (c->kind == GET) printf("get %u %s\n", c->rx, c->bad ? "bad" : "ok");
    finish(c);
    return 1;
}

int main(int argc, char **argv)
{
    static const uint8_t mac[6] = { 2, 0, 0, 0, 9, 2 };
    struct n2net_port p = { NULL, tx, now, get_mem, put_mem, rnd, woken };
    int i, k, clients = 0, servers = 0;

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc < 4) return 2;
    fd = atoi(argv[1]);
    loss = (unsigned)atoi(argv[2]);
    srand((unsigned)getpid() ^ now(NULL));
    for (i = 0; i < NCONN; i++) conns[i].kind = -1;
    net = n2net_create(&p, mac, NULL);
    n2net_set_static(net, N2NET_IP(10, 9, 0, 2), 0xffffff00u, KERNEL, 0);
    for (i = 3; i < argc; i++) {
        struct conn *c;
        for (k = 0; k <= REFUSED && strcmp(argv[i], names[k]) != 0; k++) {}
        if (k > REFUSED) return 2;
        c = new_conn(k);
        if (k == PING) {
            c->id = n2net_ping_start(net, KERNEL, 1000, 5000);
            clients++;
            continue;
        }
        n2net_open(net, k == UDPECHO || k == UDPSUM || k == UDPASK ? N2NET_DGRAM : N2NET_STREAM, &c->s);
        if (k == ECHO || k == SOURCE || k == SINK || k == UDPECHO || k == UDPSUM) {
            n2net_bind(c->s, 0, (uint16_t)atoi(argv[++i]));
            servers++;
            if (k != UDPECHO && k != UDPSUM) c->listener = n2net_listen(c->s, 16) == 0;
            if (k == SOURCE) c->n = (uint32_t)atoi(argv[++i]);
            continue;
        }
        clients++;
        c->n = (uint32_t)atoi(argv[++i]);
        if (k == PUT) c->sent = (uint32_t)atoi(argv[++i]);
        if (k == UDPASK) {
            n2net_connect(c->s, KERNEL, (uint16_t)c->n);
            n2net_send(c->s, argv[i + 1], (uint32_t)strlen(argv[i + 1]));
            i++;
        }
    }
    printf("ready\n");
    for (;;) {
        struct pollfd pf;
        uint32_t wait;
        int moved, alive;
        do {
            moved = alive = 0;
            for (i = 0; i < NCONN; i++) {
                if (conns[i].kind < 0) continue;
                moved |= run(&conns[i]);
                alive += conns[i].kind >= 0;
            }
        } while (moved);
        if (clients && !servers && !alive) break;
        wait = n2net_next_timeout(net);
        pf.fd = fd;
        pf.events = POLLIN;
        if (poll(&pf, 1, wait == FOREVER ? -1 : (int)(wait < 60000 ? wait : 60000)) > 0) {
            static uint8_t f[2048];
            ssize_t len = read(fd, f, sizeof f);
            if (len <= 0) break;
            if (!lose()) n2net_input(net, f, (uint32_t)len);
        }
        n2net_poll(net, now(NULL));
    }
    /* let the last ACKs and FINs out */
    for (i = 0; i < 50; i++) {
        struct timespec t = { 0, 10000000 };
        static uint8_t f[2048];
        struct pollfd pf;
        pf.fd = fd;
        pf.events = POLLIN;
        while (poll(&pf, 1, 0) > 0) n2net_input(net, f, (uint32_t)read(fd, f, sizeof f));
        n2net_poll(net, now(NULL));
        nanosleep(&t, NULL);
    }
    n2net_destroy(net);
    return 0;
}
