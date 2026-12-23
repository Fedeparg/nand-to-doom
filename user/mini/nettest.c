/* Network tests from user space (tests/kernel/net.py). Prints TAP lines.
 *   nettest local                 over 127.0.0.1: needs no network, runs on QEMU too
 *   nettest gateway               DHCP, ping, DNS and HTTP against the emulator's gateway
 *   nettest host TCPPORT UDPPORT  the same against test servers on the host
 *   nettest get A.B.C.D|NAME [PORT [PATH]]    prints an HTTP answer */
#include "mini.h"

static int number, failed;
static const char *test;

static void fail(int line, const char *what, int v)
{
    dprint(1, "# %s line %d: %s (value %d)\n", test, line, what, v);
    sys_exit(1);
}
#define CHECK(e) do { if (!(e)) fail(__LINE__, #e, 0); } while (0)
#define EQ(e, want) do { int v_ = (int)(e); if (v_ != (int)(want)) fail(__LINE__, #e " == " #want, v_); } while (0)

static void run(const char *name, void (*fn)(void))
{
    int st = -1, pid = sys_fork();
    if (pid == 0) {
        test = name;
        fn();
        sys_exit(0);
    }
    sys_wait4(pid, &st, 0);
    number++;
    if (st) failed++;
    dprint(1, st ? "not ok %d - %s\n" : "ok %d - %s\n", number, name);
}

/* ---- wrappers ---- */

static u32 ip4(u32 a, u32 b, u32 c, u32 d) { return a | b << 8 | c << 16 | d << 24; }   /* network order */
static u32 swap16(u32 v) { return (v & 255) << 8 | v >> 8; }
#define LOCALHOST ip4(127, 0, 0, 1)
#define GATEWAY ip4(10, 0, 2, 2)

static struct n2d_sockaddr_in addr(u32 ip, u32 port)
{
    struct n2d_sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = N2D_AF_INET;
    a.sin_port = (u16)swap16(port);
    a.sin_addr.s_addr = ip;
    return a;
}

static int sock(int type) { return SC3(SYS_socket, N2D_AF_INET, type, 0); }
static int connect_to(int fd, u32 ip, u32 port)
{
    struct n2d_sockaddr_in a = addr(ip, port);
    return SC3(SYS_connect, fd, &a, sizeof a);
}
static int bind_to(int fd, u32 ip, u32 port)
{
    struct n2d_sockaddr_in a = addr(ip, port);
    return SC3(SYS_bind, fd, &a, sizeof a);
}
static int send_to(int fd, const void *b, u32 n, u32 ip, u32 port)
{
    struct n2d_sockaddr_in a = addr(ip, port);
    return SC6(SYS_sendto, fd, b, n, 0, &a, sizeof a);
}

static void write_all(int fd, const char *b, u32 n)
{
    while (n) {
        int r = sys_write(fd, b, n);
        CHECK(r > 0);
        b += r;
        n -= (u32)r;
    }
}

static int server(u32 port)
{
    int one = 1, l = sock(N2D_SOCK_STREAM);
    CHECK(l >= 0);
    EQ(SC6(SYS_setsockopt, l, N2D_SOL_SOCKET, N2D_SO_REUSEADDR, &one, 4, 0), 0);
    EQ(bind_to(l, 0, port), 0);
    EQ(SC2(SYS_listen, l, 5), 0);
    return l;
}

/* One question to /dev/net; the answer (or -errno) */
static int ask(const char *question, char *reply, u32 size)
{
    int fd = sys_open("/dev/net", N2D_O_RDWR), r;
    if (fd < 0) return fd;
    r = question ? sys_write(fd, question, str_len(question)) : 0;
    if (r >= 0) r = sys_read(fd, reply, size - 1);
    sys_close(fd);
    if (r >= 0) reply[r] = 0;
    return r;
}

static u32 parse_ip(const char *s)
{
    u32 v[4], i;
    for (i = 0; i < 4; i++) {
        for (v[i] = 0; *s >= '0' && *s <= '9'; s++) v[i] = v[i] * 10 + (u32)(*s - '0');
        s++;
    }
    return ip4(v[0], v[1], v[2], v[3]);
}

static char pattern(u32 i) { return (char)((i * 2654435761u) >> 23); }

/* Sends and receives n pattern bytes at the same time over an echoing connection. */
static void echo_check(int fd, u32 n)
{
    static char b[5000];
    u32 i, at = 0;
    int r, st, pid = sys_fork();
    if (pid == 0) {
        while (at < n) {
            u32 c = n - at < sizeof b ? n - at : sizeof b;
            for (i = 0; i < c; i++) b[i] = pattern(at + i);
            write_all(fd, b, c);
            at += c;
        }
        EQ(SC2(SYS_shutdown, fd, N2D_SHUT_WR), 0);
        sys_exit(0);
    }
    while ((r = sys_read(fd, b, sizeof b)) > 0) {
        for (i = 0; i < (u32)r; i++) CHECK(b[i] == pattern(at + i));
        at += (u32)r;
    }
    EQ(r, 0);
    EQ(at, n);
    EQ(sys_wait4(pid, &st, 0), pid);
    EQ(st, 0);
}

/* ---- local ---- */

static void echo_server(int l, int conns)
{
    static char b[4096];
    int c, r;
    while (conns--) {
        c = SC3(SYS_accept, l, 0, 0);
        CHECK(c >= 0);
        while ((r = sys_read(c, b, sizeof b)) > 0) write_all(c, b, (u32)r);
        EQ(r, 0);
        sys_close(c);
    }
}

static void t_tcp_echo(void)
{
    int l = server(7), fd, pid = sys_fork(), i, st;
    if (pid == 0) {
        echo_server(l, 21);
        sys_exit(0);
    }
    sys_close(l);
    fd = sock(N2D_SOCK_STREAM);
    EQ(connect_to(fd, LOCALHOST, 7), 0);
    EQ(connect_to(fd, LOCALHOST, 7), -N2D_EISCONN);
    echo_check(fd, 300000);
    sys_close(fd);
    for (i = 0; i < 20; i++) {
        fd = sock(N2D_SOCK_STREAM);
        EQ(connect_to(fd, LOCALHOST, 7), 0);
        echo_check(fd, (u32)i * 100);
        sys_close(fd);
    }
    EQ(sys_wait4(pid, &st, 0), pid);
    EQ(st, 0);
}

static void t_names(void)
{
    struct n2d_sockaddr_in a, b;
    u32 len = sizeof a;
    int l = server(8), fd = sock(N2D_SOCK_STREAM), c;
    EQ(connect_to(fd, LOCALHOST, 8), 0);
    c = SC3(SYS_accept, l, &a, &len);
    CHECK(c >= 0);
    EQ(len, sizeof a);
    EQ(a.sin_addr.s_addr, LOCALHOST);
    EQ(SC3(SYS_getsockname, fd, &b, &len), 0);
    EQ(a.sin_port, b.sin_port);
    EQ(SC3(SYS_getpeername, fd, &b, &len), 0);
    EQ(b.sin_port, swap16(8));
    EQ(SC3(SYS_getpeername, l, &b, &len), -N2D_ENOTCONN);
    EQ(bind_to(sock(N2D_SOCK_STREAM), LOCALHOST, 8), -N2D_EADDRINUSE);
}

static void t_nonblocking(void)
{
    struct n2d_pollfd p[2];
    static char big[8192];
    int l = server(9), fd = sock(N2D_SOCK_STREAM), c, r, err = -1;
    u32 len = 4, sent = 0, got = 0;
    EQ(sys_fcntl(l, N2D_F_SETFL, N2D_O_NONBLOCK), 0);
    EQ(SC3(SYS_accept, l, 0, 0), -N2D_EAGAIN);
    EQ(sys_fcntl(fd, N2D_F_SETFL, N2D_O_NONBLOCK), 0);
    r = connect_to(fd, LOCALHOST, 9);
    CHECK(r == 0 || r == -N2D_EINPROGRESS);
    p[0].fd = l;
    p[0].events = N2D_POLLIN;
    p[1].fd = fd;
    p[1].events = N2D_POLLOUT;
    EQ(sys_poll(p, 2, 1000), 2);
    EQ(SC6(SYS_getsockopt, fd, N2D_SOL_SOCKET, N2D_SO_ERROR, &err, &len, 0), 0);
    EQ(err, 0);
    c = SC3(SYS_accept, l, 0, 0);
    CHECK(c >= 0);
    p[1].events = N2D_POLLIN;
    EQ(sys_poll(p + 1, 1, 20), 0);
    EQ(sys_read(fd, big, 1), -N2D_EAGAIN);
    /* fill both buffers, then drain them */
    while ((r = sys_write(fd, big, sizeof big)) > 0) sent += (u32)r;
    EQ(r, -N2D_EAGAIN);
    p[1].events = N2D_POLLOUT;
    EQ(sys_poll(p + 1, 1, 20), 0);
    sys_fcntl(fd, N2D_F_SETFL, 0);
    SC2(SYS_shutdown, fd, N2D_SHUT_WR);
    while ((r = sys_read(c, big, sizeof big)) > 0) got += (u32)r;
    EQ(r, 0);
    EQ(got, sent);
    CHECK(sent >= 32768);
}

static volatile int pipes;
static void on_pipe(int s)
{
    (void)s;
    pipes++;
}

static void t_errors(void)
{
    int fd = sock(N2D_SOCK_STREAM), l, c;
    char b[4];
    EQ(connect_to(fd, LOCALHOST, 1), -N2D_ECONNREFUSED);
    EQ(sys_write(fd, "x", 1), -N2D_ENOTCONN);
    EQ(SC2(SYS_shutdown, fd, N2D_SHUT_WR), -N2D_ENOTCONN);
    l = server(10);
    EQ(connect_to(fd, LOCALHOST, 10), 0);
    c = SC3(SYS_accept, l, 0, 0);
    CHECK(c >= 0);
    EQ(sys_write(fd, "abc", 3), 3);
    sys_close(c);                               /* with unread data: reset */
    EQ(sys_read(fd, b, 4), -N2D_ECONNRESET);
    EQ(sys_read(fd, b, 4), 0);
    on_signal(N2D_SIGPIPE, on_pipe, 0);
    EQ(sys_write(fd, "x", 1), -N2D_EPIPE);
    EQ(pipes, 1);
    EQ(SC3(SYS_socket, N2D_AF_INET, 7, 0), -N2D_EPROTONOSUPPORT);
}

static void t_udp(void)
{
    struct n2d_sockaddr_in from;
    u32 len = sizeof from;
    static char b[3000];
    int s = sock(N2D_SOCK_DGRAM), c = sock(N2D_SOCK_DGRAM), pid, st;
    EQ(bind_to(s, 0, 53), 0);
    pid = sys_fork();
    if (pid == 0) {
        int n = SC6(SYS_recvfrom, s, b, sizeof b, 0, &from, &len);
        EQ(n, 1472);
        EQ(SC6(SYS_sendto, s, b, 5, 0, &from, sizeof from), 5);
        sys_exit(0);
    }
    EQ(send_to(c, b, 1473, LOCALHOST, 53), -90);
    EQ(send_to(c, b, 1472, LOCALHOST, 53), 1472);
    EQ(SC6(SYS_recvfrom, c, b, sizeof b, 0, &from, &len), 5);
    EQ(from.sin_port, swap16(53));
    EQ(sys_wait4(pid, &st, 0), pid);
    EQ(st, 0);
}

static void t_ping_self(void)
{
    char r[300];
    CHECK(ask("ping 127.0.0.1", r, sizeof r) > 0);
    CHECK(str_eq(r, "ok 0\n"));
    CHECK(ask("resolve localhost\n", r, sizeof r) > 0);
    CHECK(str_eq(r, "ok 127.0.0.1\n"));
    EQ(ask("dance", r, sizeof r), -N2D_EINVAL);
    EQ(ask("ping me", r, sizeof r), -N2D_EINVAL);
    CHECK(ask(NULL, r, sizeof r) > 0);
    CHECK(memcmp(r, "state ", 6) == 0);
}

/* Closing by exit, in the middle of everything, must not break the kernel. */
static void t_abandon(void)
{
    int i, st;
    for (i = 0; i < 30; i++) {
        int pid = sys_fork();
        if (pid == 0) {
            int l = server(20 + (u32)i % 3), fd = sock(N2D_SOCK_STREAM);
            static char b[20000];
            connect_to(fd, LOCALHOST, 20 + (u32)i % 3);
            sys_fcntl(fd, N2D_F_SETFL, N2D_O_NONBLOCK);
            sys_write(fd, b, (u32)i * 600);
            if (i % 2) sys_read(SC3(SYS_accept, l, 0, 0), b, 100);
            sys_exit(0);
        }
        EQ(sys_wait4(pid, &st, 0), pid);
        EQ(st, 0);
    }
}

/* ---- against the gateway ---- */

static void t_dhcp(void)
{
    static const char want[] = "state up\nip 10.0.2.15\nmask 255.255.255.0\ngateway 10.0.2.2\ndns 10.0.2.2\n";
    char r[300];
    CHECK(ask("wait", r, sizeof r) > 0);
    dprint(1, "# dhcp: %s", r);
    CHECK(str_eq(r, "ok 10.0.2.15\n"));
    CHECK(ask(NULL, r, sizeof r) > 0);
    CHECK(memcmp(r, want, sizeof want - 1) == 0);
}

static void t_ping(void)
{
    char r[300];
    CHECK(ask("ping 10.0.2.2", r, sizeof r) > 0);
    dprint(1, "# ping: %s", r);
    CHECK(memcmp(r, "ok ", 3) == 0);
    CHECK(ask("ping 10.0.2.99", r, sizeof r) > 0);
    CHECK(str_eq(r, "error 110\n"));
}

static void t_dns(void)
{
    char r[300];
    CHECK(ask("resolve www.n2d", r, sizeof r) > 0);
    CHECK(str_eq(r, "ok 10.0.2.2\n"));
    CHECK(ask("resolve no-such-name.n2d", r, sizeof r) > 0);
    CHECK(str_eq(r, "error 2\n"));
}

/* Returns the length of the answer; the first bytes stay in head. */
static u32 http_get(u32 ip, u32 port, const char *path, char *head, u32 size, int print)
{
    static char b[4096];
    char req[300];
    int fd = sock(N2D_SOCK_STREAM), r, n;
    u32 total = 0;
    CHECK(fd >= 0);
    EQ(connect_to(fd, ip, port), 0);
    n = snprint(req, sizeof req, "GET %s HTTP/1.0\r\nHost: test\r\n\r\n", path);
    write_all(fd, req, (u32)n);
    while ((r = sys_read(fd, b, sizeof b)) > 0) {
        if (print) sys_write(1, b, (u32)r);
        for (n = 0; n < r; n++)
            if (total + (u32)n < size - 1) head[total + (u32)n] = b[n];
        total += (u32)r;
    }
    EQ(r, 0);
    head[total < size - 1 ? total : size - 1] = 0;
    sys_close(fd);
    return total;
}

static int contains(const char *s, const char *what)
{
    u32 n = str_len(what);
    for (; *s; s++)
        if (memcmp(s, what, n) == 0) return 1;
    return 0;
}

static void t_http(void)
{
    static char b[4096];
    int i;
    CHECK(http_get(GATEWAY, 80, "/", b, sizeof b, 0) > 200);
    CHECK(memcmp(b, "HTTP/1.1 200 ", 13) == 0);
    CHECK(contains(b, "<title>"));
    http_get(GATEWAY, 80, "/nothing-here", b, sizeof b, 0);
    CHECK(memcmp(b, "HTTP/1.1 404 ", 13) == 0);
    for (i = 0; i < 20; i++) CHECK(http_get(GATEWAY, 80, "/", b, sizeof b, 0) > 200);
}

static void t_http_big(void)
{
    static char b[4096];
    int fd = sock(N2D_SOCK_STREAM), r, i;
    u32 total = 0, at = 0, t = now_ms();
    int nl = 0;
    EQ(connect_to(fd, GATEWAY, 80), 0);
    write_all(fd, "GET /pattern/1000000 HTTP/1.1\r\nHost: n2d\r\n\r\n", 44);
    while ((r = sys_read(fd, b, sizeof b)) > 0) {
        for (i = 0; i < r; i++) {
            if (nl < 4) {                       /* header, up to the empty line */
                if (b[i] == '\n' || b[i] == '\r') nl++;
                else nl = 0;
                continue;
            }
            CHECK(b[i] == pattern(at));
            at++;
        }
        total += (u32)r;
    }
    EQ(r, 0);
    EQ(at, 1000000);
    dprint(1, "# %u bytes in %u ms\n", total, now_ms() - t);
}

static void t_refused(void) { EQ(connect_to(sock(N2D_SOCK_STREAM), GATEWAY, 1), -N2D_ECONNREFUSED); }

/* ---- against servers on the host ---- */

static u32 tcp_port, udp_port;

static void t_host_tcp(void)
{
    int fd = sock(N2D_SOCK_STREAM);
    u32 t = now_ms();
    EQ(connect_to(fd, GATEWAY, tcp_port), 0);
    echo_check(fd, 1000000);
    dprint(1, "# 1 MB both ways in %u ms\n", now_ms() - t);
}

static void t_host_parallel(void)
{
    int i, st;
    for (i = 0; i < 8; i++)
        if (sys_fork() == 0) {
            int fd = sock(N2D_SOCK_STREAM);
            EQ(connect_to(fd, GATEWAY, tcp_port), 0);
            echo_check(fd, 50000 + (u32)i);
            sys_exit(0);
        }
    for (i = 0; i < 8; i++) {
        CHECK(sys_wait4(-1, &st, 0) > 0);
        EQ(st, 0);
    }
}

static void t_host_udp(void)
{
    struct n2d_sockaddr_in from;
    struct n2d_pollfd p;
    static char b[1472], in[2000];
    u32 len, i, n, tries;
    int s = sock(N2D_SOCK_DGRAM);
    for (i = 0; i < sizeof b; i++) b[i] = pattern(i);
    p.fd = s;
    p.events = N2D_POLLIN;
    for (n = 1; n <= sizeof b; n += 1471 / 3) {
        for (tries = 0; tries < 5; tries++) {
            EQ(send_to(s, b, n, GATEWAY, udp_port), n);
            if (sys_poll(&p, 1, 2000) == 1) break;
        }
        CHECK(tries < 5);
        len = sizeof from;
        EQ(SC6(SYS_recvfrom, s, in, sizeof in, 0, &from, &len), n);
        EQ(from.sin_port, swap16(udp_port));
        EQ(from.sin_addr.s_addr, GATEWAY);
        CHECK(memcmp(in, b, n) == 0);
    }
}

static u32 number_arg(const char *s)
{
    u32 v = 0;
    while (*s >= '0' && *s <= '9') v = v * 10 + (u32)(*s++ - '0');
    return v;
}

int main(int argc, char **argv);
int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    static char r[300], q[300];

    test = mode;
    if (str_eq(mode, "local")) {
        run("tcp_echo", t_tcp_echo);
        run("names", t_names);
        run("nonblocking", t_nonblocking);
        run("errors", t_errors);
        run("udp", t_udp);
        run("ping_self", t_ping_self);
        run("abandon", t_abandon);
    } else if (str_eq(mode, "gateway")) {
        run("dhcp", t_dhcp);
        run("ping", t_ping);
        run("dns", t_dns);
        run("http", t_http);
        run("http_big", t_http_big);
        run("refused", t_refused);
    } else if (str_eq(mode, "host") && argc == 4) {
        tcp_port = number_arg(argv[2]);
        udp_port = number_arg(argv[3]);
        run("dhcp", t_dhcp);
        run("host_tcp", t_host_tcp);
        run("host_parallel", t_host_parallel);
        run("host_udp", t_host_udp);
    } else if (str_eq(mode, "get") && argc >= 3) {
        CHECK(ask("wait", r, sizeof r) > 0);
        snprint(q, sizeof q, "resolve %s", argv[2]);
        CHECK(ask(q, r, sizeof r) > 0);
        if (memcmp(r, "ok ", 3) != 0) {
            dprint(2, "nettest: %s: %s", argv[2], r);
            return 1;
        }
        http_get(parse_ip(r + 3), argc > 3 ? number_arg(argv[3]) : 80, argc > 4 ? argv[4] : "/", q, sizeof q, 1);
        return 0;
    } else {
        dprint(2, "usage: nettest local | gateway | host TCP UDP | get HOST [PORT [PATH]]\n");
        return 2;
    }
    dprint(1, "1..%d\n# %d failed\n", number, failed);
    return failed != 0;
}
