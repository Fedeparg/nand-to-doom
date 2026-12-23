#include "mini.h"

int fmt_format(char *buf, u32 size, const char *fmt, const u32 *args);
void vdprint(int fd, const char *fmt, const u32 *args);

void vdprint(int fd, const char *fmt, const u32 *args)
{
    char b[512];
    int n = fmt_format(b, sizeof b, fmt, args);
    if (n > (int)sizeof b - 1) n = (int)sizeof b - 1;
    sys_write(fd, b, (u32)n);
}

void sys_exit(int code)
{
    SC1(SYS_exit, code);
    for (;;) {}
}

int msleep(u32 ms)
{
    struct n2d_timespec t;
    t.tv_sec = ms / 1000;
    t.tv_nsec = (int)(ms % 1000) * 1000000;
    t.pad_ = 0;
    return sys_nanosleep(&t, NULL);
}

int on_signal(int sig, void (*fn)(int), u32 mask)
{
    struct n2d_sigaction a;
    a.handler = fn;
    a.mask = mask;
    a.flags = 0;
    a.restorer = sig_restorer;
    return sys_sigaction(sig, &a, NULL);
}

u32 now_ms(void)
{
    struct n2d_timespec t;
    sys_clock(N2D_CLOCK_MONOTONIC, &t);
    return (u32)t.tv_sec * 1000 + (u32)t.tv_nsec / 1000000;
}
