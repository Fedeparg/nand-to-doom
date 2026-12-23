/* Driven by tests/kernel/run.py: announces what it expects, checks it. */
#include "mini.h"

static volatile int ints;
static void on_int(int s) { (void)s; ints++; }

static void expect(const char *step, int got, const char *buf, const char *want)
{
    int n = (int)str_len(want);
    int ok = got == n && !memcmp(buf, want, (u32)n);
    dprint(1, "%s - %s (%d)\n", ok ? "ok" : "not ok", step, got);
}

/* The interrupt step needs the ^C to arrive while this process is blocked in read: one typed
 * earlier runs the handler first and the read then rightly waits for input that never comes. So
 * a child asks for the ^C, after it has seen its parent asleep. Returns the child. */
static int ask_when_asleep(const char *ready)
{
    struct n2d_procinfo p;
    int parent = sys_getpid(), child = sys_fork();
    u32 i;

    if (child) return child;
    for (;;) {
        for (i = 0; SC2(SYS_procinfo, i, &p) == 0; i++)
            if (p.pid == parent && p.state == N2D_PS_SLEEPING) {
                dprint(1, ready);
                sys_exit(0);
            }
        msleep(10);
    }
}

/* Typing far ahead of the reader: what does not fit is lost by whole lines. */
static void flood(void)
{
    char b[200];
    u32 mode = N2D_TTY_NOECHO;
    int fl = sys_fcntl(0, N2D_F_GETFL, 0), n, torn = 0, lines = 0;
    sys_ioctl(0, N2D_IOC_TTY_SETMODE, (u32)&mode);
    sys_fcntl(0, N2D_F_SETFL, (u32)fl | N2D_O_NONBLOCK);
    dprint(1, "READY flood\n");
    for (n = 0; ints < 2 && n < 200; n++) msleep(100);      /* ^C ends it */
    while ((n = sys_read(0, b, sizeof b)) > 0) {
        lines++;
        if (n != 40 || b[0] != '<' || b[38] != '>') torn++;
    }
    dprint(1, "%s - type-ahead (%d lines, %d torn)\n", lines >= 90 && !torn ? "ok" : "not ok", lines, torn);
    sys_fcntl(0, N2D_F_SETFL, (u32)fl);
    mode = 0;
    sys_ioctl(0, N2D_IOC_TTY_SETMODE, (u32)&mode);
}

int main(void);
int main(void)
{
    char b[200];
    u32 mode;
    struct n2d_pollfd p;
    int n, fl, child, st;

    on_signal(N2D_SIGINT, on_int, 0);
    dprint(1, "READY line\n");
    expect("line", sys_read(0, b, sizeof b), b, "hello\n");
    dprint(1, "READY edit\n");
    expect("erase and kill", sys_read(0, b, sizeof b), b, "good\n");
    dprint(1, "READY partial\n");
    n = sys_read(0, b, 3);
    expect("short read", n, b, "abc");
    expect("rest of line", sys_read(0, b, sizeof b), b, "def\n");
    dprint(1, "READY eof\n");
    n = sys_read(0, b, sizeof b);
    dprint(1, "\n");                        /* the echo ended without a newline */
    expect("eof after text", n, b, "xyz");
    dprint(1, "READY eof2\n");
    expect("eof", sys_read(0, b, sizeof b), b, "");
    child = ask_when_asleep("READY intr\n");
    n = sys_read(0, b, sizeof b);
    dprint(1, "%s - interrupt (%d)\n", n == -N2D_EINTR && ints == 1 ? "ok" : "not ok", n);
    sys_wait4(child, &st, 0);
    p.fd = 0;
    p.events = N2D_POLLIN;
    dprint(1, "%s - poll empty\n", sys_poll(&p, 1, 20) == 0 ? "ok" : "not ok");
    fl = sys_fcntl(0, N2D_F_GETFL, 0);
    sys_fcntl(0, N2D_F_SETFL, (u32)fl | N2D_O_NONBLOCK);
    dprint(1, "%s - nonblocking\n", sys_read(0, b, 1) == -N2D_EAGAIN ? "ok" : "not ok");
    sys_fcntl(0, N2D_F_SETFL, (u32)fl);
    mode = N2D_TTY_RAW | N2D_TTY_NOECHO;
    sys_ioctl(0, N2D_IOC_TTY_SETMODE, (u32)&mode);
    dprint(1, "READY raw\n");
    n = sys_poll(&p, 1, 5000);
    for (n = 0; n < 5;) {
        int r = sys_read(0, b + n, sizeof b - (u32)n);
        if (r <= 0) break;
        n += r;
    }
    expect("raw bytes", n, b, "a\003\004\r\177");
    dprint(1, "%s - no signal in raw mode\n", ints == 1 ? "ok" : "not ok");
    mode = 0;
    sys_ioctl(0, N2D_IOC_TTY_SETMODE, (u32)&mode);
    flood();
    dprint(1, "1..12\n");
    return 0;
}
