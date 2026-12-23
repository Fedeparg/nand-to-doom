/* The system calls the library needs, on top of the host's. */
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdint.h>
#include <errno.h>

extern int n2d_errno;

static long ret(long r)
{
    if (r < 0)
        n2d_errno = errno;
    return r;
}

long n2d_read(int fd, void *p, unsigned long n) { return ret(read(fd, p, n)); }
long n2d_write(int fd, const void *p, unsigned long n) { return ret(write(fd, p, n)); }
int n2d_close(int fd) { return (int)ret(close(fd)); }
long n2d_lseek(int fd, long off, int whence) { return ret(lseek(fd, off, whence)); }
int n2d_open(const char *p, int flags, int mode) { return (int)ret(open(p, flags, mode)); }
int n2d_fcntl(int fd, int cmd, int arg) { return (int)ret(fcntl(fd, cmd, arg)); }
int n2d_unlink(const char *p) { return (int)ret(unlink(p)); }
int n2d_rmdir(const char *p) { return (int)ret(rmdir(p)); }
int n2d_isatty(int fd) { return isatty(fd); }
int n2d_getpid(void) { return getpid(); }
void n2d__Exit(int status) { _exit(status); }

/* a fake program break over a static arena */
#define ARENA (64UL << 20)
static unsigned char arena[ARENA] __attribute__((aligned(4096)));
static uintptr_t brk_now;

uintptr_t n2d___sys_brk(uintptr_t want)
{
    uintptr_t lo = (uintptr_t)arena;

    if (!brk_now)
        brk_now = lo + 8;       /* deliberately misaligned start */
    if (want >= lo && want <= lo + ARENA)
        brk_now = want;
    return brk_now;
}
