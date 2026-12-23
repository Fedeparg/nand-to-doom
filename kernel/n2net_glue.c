/* Adapter: the n2net TCP/IP stack (net/) behind the socket system calls, on the
 * N2D Ethernet device, plus the control file /dev/net.
 *
 * /dev/net (extension; there is no other way from user space to what is not a
 * socket). Each open file is one conversation:
 *   read without a command    the configuration, one "name value" per line:
 *                             state (down|dhcp|up), ip, mask, gateway, dns, mac
 *   write "ping A.B.C.D"      then read: "ok MS" or "error ERRNO"
 *   write "resolve NAME"      then read: "ok A.B.C.D" or "error ERRNO"
 *   write "wait"              then read: "ok A.B.C.D" once there is an address;
 *                             restarts DHCP if it had given up
 *   write "static IP MASK GATEWAY DNS"    then read: "ok"
 * The read blocks until the answer is there (poll and O_NONBLOCK work); after
 * the answer comes end of file, and a new command may be written. */
#include "../net/n2net.h"

#include "net_if.h"
#include "vfs.h"
#include "proc.h"

void n2net_start(void);

#define DHCP_PATIENCE_MS 30000u         /* then assume that there is no network */

static struct n2net *net;
static struct ktimer timer;
static u32 dhcp_began;

/* ---- port ---- */

static uint32_t port_now(void *ctx)
{
    (void)ctx;
    return (uint32_t)div64_32(time_now(), machine.hz / 1000, NULL);
}

static void port_tx(void *ctx, const void *frame, uint32_t len)
{
    (void)ctx;
    if (machine.features & N2D_FEAT_NET) netdev_tx(frame, len);
}

/* Never from memory that processes were promised. */
static void *port_alloc(void *ctx, uint32_t size)
{
    (void)ctx;
    return vm_available() > size / PAGE_SIZE ? kmalloc(size) : NULL;
}
static void port_free(void *ctx, void *p) { (void)ctx; kfree(p); }

static uint32_t port_random(void *ctx)
{
    uint32_t v;
    (void)ctx;
    random_bytes(&v, sizeof v);
    return v;
}

static void port_wakeup(void *ctx, struct n2net_sock *s)
{
    (void)ctx;
    if (s) {
        sock_wakeup((struct ksock *)s);
    } else {
        wakeup(&net);
        poll_notify();
    }
}

/* Any call into the stack can change when it next needs the clock. */
static void rearm(void)
{
    u32 ms = n2net_next_timeout(net);
    if (ms == N2NET_NEVER) timer_stop(&timer);
    else timer_start(&timer, time_now() + ms_to_ticks(ms));
}

static void timer_fired(void *arg)
{
    struct n2net_ifinfo i;
    (void)arg;
    n2net_get_ifinfo(net, &i);
    if (i.state == N2NET_DHCP_RUNNING && port_now(NULL) - dhcp_began >= DHCP_PATIENCE_MS)
        n2net_set_static(net, 0, 0, 0, 0);
    else
        n2net_poll(net, port_now(NULL));
    rearm();
}

static void frame_in(const void *frame, u32 len)
{
    random_stir((u32)time_now());
    n2net_input(net, frame, len);
    rearm();
}

static void start_dhcp(void)
{
    dhcp_began = port_now(NULL);
    n2net_dhcp_start(net);
}

/* ---- struct netstack ---- */

#define S(k) ((struct n2net_sock *)(k))

static void put_addr(struct n2d_sockaddr_in *a, uint32_t ip, uint16_t port)
{
    u8 *p, *q;
    if (!a) return;
    memset(a, 0, sizeof *a);
    a->sin_family = N2D_AF_INET;
    p = (u8 *)&a->sin_port;
    q = (u8 *)&a->sin_addr.s_addr;
    p[0] = (u8)(port >> 8);
    p[1] = (u8)port;
    q[0] = (u8)(ip >> 24);
    q[1] = (u8)(ip >> 16);
    q[2] = (u8)(ip >> 8);
    q[3] = (u8)ip;
}

static uint32_t addr_ip(const struct n2d_sockaddr_in *a)
{
    const u8 *q = (const u8 *)&a->sin_addr.s_addr;
    return N2NET_IP(q[0], q[1], q[2], q[3]);
}

static uint16_t addr_port(const struct n2d_sockaddr_in *a)
{
    const u8 *p = (const u8 *)&a->sin_port;
    return (uint16_t)(p[0] << 8 | p[1]);
}

static int done(int r)
{
    rearm();
    return r;
}

static int g_open(int type, struct ksock **out)
{
    struct n2net_sock *s;
    int r = n2net_open(net, type, &s);
    if (r == 0) *out = (struct ksock *)s;
    return r;
}
static void g_close(struct ksock *s)
{
    n2net_close(S(s));
    rearm();
}
static int g_bind(struct ksock *s, const struct n2d_sockaddr_in *a) { return n2net_bind(S(s), addr_ip(a), addr_port(a)); }
static int g_listen(struct ksock *s, int backlog) { return n2net_listen(S(s), backlog); }
static int g_accept(struct ksock *s, struct ksock **out, struct n2d_sockaddr_in *peer)
{
    struct n2net_sock *c;
    uint32_t ip;
    uint16_t port;
    int r = n2net_accept(S(s), &c, &ip, &port);
    if (r < 0) return r;
    *out = (struct ksock *)c;
    put_addr(peer, ip, port);
    return 0;
}
static int g_connect(struct ksock *s, const struct n2d_sockaddr_in *a)
{
    return done(n2net_connect(S(s), addr_ip(a), addr_port(a)));
}
static int g_send(struct ksock *s, const void *buf, u32 n, const struct n2d_sockaddr_in *to)
{
    return done(to ? n2net_sendto(S(s), buf, n, addr_ip(to), addr_port(to)) : n2net_send(S(s), buf, n));
}
static int g_recv(struct ksock *s, void *buf, u32 n, struct n2d_sockaddr_in *from)
{
    uint32_t ip = 0;
    uint16_t port = 0;
    int r = n2net_recvfrom(S(s), buf, n, &ip, &port);
    if (r >= 0) put_addr(from, ip, port);
    return done(r);
}
static int g_peek(struct ksock *s, u32 off, void *buf, u32 n) { return n2net_peek(S(s), off, buf, n); }
static int g_shutdown(struct ksock *s, int how) { return done(n2net_shutdown(S(s), how)); }
static int g_getname(struct ksock *s, int peer, struct n2d_sockaddr_in *a)
{
    uint32_t ip;
    uint16_t port;
    int r = peer ? n2net_getpeername(S(s), &ip, &port) : n2net_getsockname(S(s), &ip, &port);
    if (r == 0) put_addr(a, ip, port);
    return r;
}
static int g_setopt(struct ksock *s, int level, int name, int v) { return n2net_setopt(S(s), level, name, v); }
static int g_getopt(struct ksock *s, int level, int name, int *v) { return n2net_getopt(S(s), level, name, v); }
static u32 g_poll(struct ksock *s) { return n2net_pollbits(S(s)); }

static const struct netstack stack = {
    .open = g_open, .close = g_close, .bind = g_bind, .listen = g_listen, .accept = g_accept,
    .connect = g_connect, .send = g_send, .recv = g_recv, .peek = g_peek, .shutdown = g_shutdown,
    .getname = g_getname, .setopt = g_setopt, .getopt = g_getopt, .poll = g_poll
};

/* ---- /dev/net ---- */

enum { ASK_NOTHING, ASK_PING, ASK_NAME, ASK_ADDRESS, ANSWERED };

struct talk {
    int what, id;
    u32 len, pos;
    char text[256];
};

static void drop_question(struct talk *t)
{
    if (t->what == ASK_PING) n2net_ping_cancel(net, t->id);
    if (t->what == ASK_NAME) n2net_dns_cancel(net, t->id);
    t->what = ASK_NOTHING;
    t->len = t->pos = 0;
}

#define OCTETS(ip) (ip) >> 24, (ip) >> 16 & 255, (ip) >> 8 & 255, (ip) & 255

static void answer(struct talk *t, int r, const char *fmt, u32 a, u32 b, u32 c, u32 d)
{
    if (r < 0) t->len = (u32)ksnprintf(t->text, sizeof t->text, "error %d\n", -r);
    else t->len = (u32)ksnprintf(t->text, sizeof t->text, fmt, a, b, c, d);
    t->pos = 0;
    t->what = ANSWERED;
}

/* Is the answer to the pending question there? */
static int settled(struct talk *t)
{
    struct n2net_ifinfo i;
    uint32_t v = 0;
    int r;

    switch (t->what) {
    case ASK_PING:
        r = n2net_ping_result(net, t->id, &v);
        if (r != N2NET_EAGAIN) answer(t, r, "ok %u\n", v, 0, 0, 0);
        break;
    case ASK_NAME:
        r = n2net_dns_result(net, t->id, &v);
        if (r != N2NET_EAGAIN) answer(t, r, "ok %u.%u.%u.%u\n", OCTETS(v));
        break;
    case ASK_ADDRESS:
        n2net_get_ifinfo(net, &i);
        if (i.state != N2NET_DHCP_RUNNING)
            answer(t, i.state == N2NET_UP ? 0 : N2NET_ENETUNREACH, "ok %u.%u.%u.%u\n", OCTETS(i.ip));
        break;
    default: break;
    }
    return t->what == ANSWERED;
}

static void describe(struct talk *t)
{
    static const char *const states[] = { "down", "dhcp", "up" };
    struct n2net_ifinfo i;
    u32 n;

    n2net_get_ifinfo(net, &i);
    n = (u32)ksnprintf(t->text, sizeof t->text, "state %s\nip %u.%u.%u.%u\nmask %u.%u.%u.%u\n",
                       states[i.state], OCTETS(i.ip), OCTETS(i.mask));
    n += (u32)ksnprintf(t->text + n, sizeof t->text - n, "gateway %u.%u.%u.%u\ndns %u.%u.%u.%u\n",
                        OCTETS(i.gateway), OCTETS(i.dns));
    n += (u32)ksnprintf(t->text + n, sizeof t->text - n, "mac %02x:%02x:%02x:%02x:%02x:%02x\n",
                        i.mac[0], i.mac[1], i.mac[2], i.mac[3], i.mac[4], i.mac[5]);
    t->len = n;
    t->pos = 0;
    t->what = ANSWERED;
}

static int talk_open(struct file *f)
{
    f->priv = kzalloc(sizeof(struct talk));
    return f->priv ? 0 : -N2D_ENOMEM;
}

static void talk_release(struct file *f)
{
    if (!f->priv) return;
    drop_question(f->priv);
    kfree(f->priv);
}

static int talk_read(struct file *f, u32 ubuf, u32 n)
{
    struct talk *t = f->priv;
    int r;

    if (t->what == ASK_NOTHING) describe(t);
    while (!settled(t)) {
        if (f->flags & N2D_O_NONBLOCK) return -N2D_EAGAIN;
        r = sleep_on(&net);
        if (r < 0) return r;
    }
    n = min_u32(n, t->len - t->pos);
    if (copy_to_user(ubuf, t->text + t->pos, n) < 0) return -N2D_EFAULT;
    t->pos += n;
    return (int)n;
}

/* Cuts the next word off *p. */
static char *word(char **p)
{
    char *w;
    while (**p == ' ') (*p)++;
    w = *p;
    while (**p && **p != ' ') (*p)++;
    if (**p) *(*p)++ = 0;
    return w;
}

/* A literal address, through the resolver's parser. */
static int literal(const char *s, uint32_t *ip)
{
    int id, r;
    const char *c;
    for (c = s; *c; c++)
        if (*c != '.' && (*c < '0' || *c > '9')) return -N2D_EINVAL;
    id = n2net_dns_start(net, s);
    if (id < 0) return id;
    r = n2net_dns_result(net, id, ip);
    if (r == N2NET_EAGAIN) {            /* it took it for a name */
        n2net_dns_cancel(net, id);
        r = -N2D_EINVAL;
    }
    return r;
}

static int talk_write(struct file *f, u32 ubuf, u32 n)
{
    struct talk *t = f->priv;
    struct n2net_ifinfo i;
    char line[280], *p = line, *cmd;
    uint32_t ip[4];
    int r, k;

    if (n >= sizeof line) return -N2D_EINVAL;
    if (copy_from_user(line, ubuf, n) < 0) return -N2D_EFAULT;
    if (n && line[n - 1] == '\n') line[n - 1] = 0;
    line[n] = 0;
    drop_question(t);
    cmd = word(&p);
    if (str_eq(cmd, "ping")) {
        r = literal(word(&p), &ip[0]);
        if (r == 0) r = n2net_ping_start(net, ip[0], 56, 5000);
        if (r >= 0) t->what = ASK_PING;
        t->id = r;
    } else if (str_eq(cmd, "resolve")) {
        r = n2net_dns_start(net, word(&p));
        if (r >= 0) t->what = ASK_NAME;
        t->id = r;
    } else if (str_eq(cmd, "wait")) {
        n2net_get_ifinfo(net, &i);
        if (i.state == N2NET_DOWN && (machine.features & N2D_FEAT_NET)) start_dhcp();
        t->what = ASK_ADDRESS;
        r = 0;
    } else if (str_eq(cmd, "static")) {
        for (k = r = 0; k < 4 && r == 0; k++) r = literal(word(&p), &ip[k]);
        if (r == 0) {
            n2net_set_static(net, ip[0], ip[1], ip[2], ip[3]);
            answer(t, 0, "ok\n", 0, 0, 0, 0);
        }
    } else {
        r = -N2D_EINVAL;
    }
    rearm();
    if (r == -N2D_EINVAL) return r;
    if (r < 0) answer(t, r, "", 0, 0, 0, 0);
    return (int)n;
}

static u32 talk_poll(struct file *f)
{
    struct talk *t = f->priv;
    return N2D_POLLOUT | (t->what == ASK_NOTHING || settled(t) ? N2D_POLLIN : 0);
}

static const struct fileops talk_ops = {
    .read = talk_read, .write = talk_write, .poll = talk_poll, .release = talk_release
};
static const struct device talk_dev = { "net", N2D_S_IFCHR | 0666, &talk_ops, talk_open, NULL };

/* ---- start ---- */

/* Before devfs is mounted, after the timers work. */
void n2net_start(void)
{
    static const struct netdev_ops dev = { frame_in };
    static const struct n2net_port port = {
        NULL, port_tx, port_now, port_alloc, port_free, port_random, port_wakeup
    };
    u8 mac[6];
    int r;

    memset(mac, 0, sizeof mac);
    timer.fn = timer_fired;
    r = netdev_init(&dev, mac);
    net = n2net_create(&port, mac, NULL);
    if (!net) panic("no memory for the network stack");
    net_register(&stack);
    device_register(&talk_dev);
    if (r == 0) start_dhcp();
    rearm();
}
