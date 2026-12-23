/* System calls that are (nearly) the POSIX function of the same name. */
#include <stdarg.h>
#include <stdio.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/utsname.h>
#include <sys/reboot.h>
#include <sys/random.h>
#include <poll.h>
#include "sys.h"

typedef char check_stat_size[(sizeof(long) != 4 || sizeof(struct stat) == 64) ? 1 : -1];
typedef char check_utsname_size[(sizeof(long) != 4 || sizeof(struct utsname) == 160) ? 1 : -1];

ssize_t read(int fd, void *buf, size_t n) { return __sys_read(fd, buf, n); }
ssize_t write(int fd, const void *buf, size_t n) { return __sys_write(fd, buf, n); }
int close(int fd) { return __sys_close(fd); }
off_t lseek(int fd, off_t off, int whence) { return __sys_lseek(fd, off, whence); }

static unsigned int mode_arg(int flags, va_list ap)
{
    return (flags & O_CREAT) ? va_arg(ap, unsigned int) : 0;
}

int open(const char *path, int flags, ...)
{
    va_list ap;
    unsigned int mode;

    va_start(ap, flags);
    mode = mode_arg(flags, ap);
    va_end(ap);
    return __sys_openat(AT_FDCWD, path, flags, mode);
}

int openat(int dirfd, const char *path, int flags, ...)
{
    va_list ap;
    unsigned int mode;

    va_start(ap, flags);
    mode = mode_arg(flags, ap);
    va_end(ap);
    return __sys_openat(dirfd, path, flags, mode);
}

int creat(const char *path, mode_t mode)
{
    return open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
}

int fcntl(int fd, int cmd, ...)
{
    va_list ap;
    long arg = 0;

    va_start(ap, cmd);
    if (cmd == F_DUPFD || cmd == F_SETFD || cmd == F_SETFL)
        arg = va_arg(ap, int);
    va_end(ap);
    return __sys_fcntl(fd, cmd, arg);
}

static int window_size(int fd, struct winsize *ws)
{
    unsigned int size[2];

    if (__sys_ioctl(fd, N2D_IOC_TTY_GETSIZE, size) < 0)
        return -1;
    ws->ws_col = (unsigned short)size[0];
    ws->ws_row = (unsigned short)size[1];
    ws->ws_xpixel = 0;
    ws->ws_ypixel = 0;
    return 0;
}

/* Argument layouts are those of kernel/docs/VFS.md. */
static int set_window_size(int fd, const struct winsize *ws)
{
    unsigned int size[2];

    size[0] = ws->ws_col;
    size[1] = ws->ws_row;
    return __sys_ioctl(fd, N2D_IOC_TTY_SETSIZE, size);
}

int ioctl(int fd, unsigned long req, ...)
{
    va_list ap;
    void *arg = NULL;

    va_start(ap, req);
    if (req != N2D_IOC_FB_PRESENT && req != N2D_IOC_AUDIO_LEVEL)
        arg = va_arg(ap, void *);       /* an int argument travels the same way */
    va_end(ap);
    if (req == TIOCGWINSZ)
        return window_size(fd, arg);
    if (req == TIOCSWINSZ)
        return set_window_size(fd, arg);
    return __sys_ioctl(fd, req, arg);
}

int dup(int fd) { return __sys_dup(fd); }

int dup2(int fd, int newfd)
{
    if (fd == newfd)    /* dup3 rejects this; dup2 only checks fd */
        return __sys_fcntl(fd, F_GETFD, 0) < 0 ? -1 : newfd;
    return __sys_dup3(fd, newfd, 0);
}

int pipe(int fds[2]) { return __sys_pipe2(fds, 0); }
pid_t fork(void) { return __sys_fork(); }

int execve(const char *path, char *const argv[], char *const envp[])
{
    return __sys_execve(path, argv, envp);
}

void _exit(int status)
{
    for (;;)
        __sys_exit_group(status);
}

pid_t getpid(void) { return __sys_getpid(); }
pid_t getppid(void) { return __sys_getppid(); }
int chdir(const char *path) { return __sys_chdir(path); }

char *getcwd(char *buf, size_t size)
{
    return __sys_getcwd(buf, size) < 0 ? NULL : buf;
}

int unlink(const char *path) { return __sys_unlinkat(AT_FDCWD, path, 0); }
int rmdir(const char *path) { return __sys_unlinkat(AT_FDCWD, path, AT_REMOVEDIR); }
int ftruncate(int fd, off_t len) { return __sys_ftruncate(fd, len); }
int fsync(int fd) { return __sys_fsync(fd); }
void sync(void) { __sys_sync(); }

int rename(const char *from, const char *to)
{
    return __sys_renameat(AT_FDCWD, from, AT_FDCWD, to);
}

/* One user: everything may be read and written; executing takes an x bit. */
int access(const char *path, int mode)
{
    struct stat st;

    if (stat(path, &st) < 0)
        return -1;
    if ((mode & X_OK) && !S_ISDIR(st.st_mode) && !(st.st_mode & 0111)) {
        errno = EACCES;
        return -1;
    }
    return 0;
}

int fstatat(int dirfd, const char *path, struct stat *st, int flags)
{
    return __sys_fstatat(dirfd, path, st, flags);
}

int stat(const char *path, struct stat *st) { return fstatat(AT_FDCWD, path, st, 0); }
/* v1 has no symbolic link calls */
int lstat(const char *path, struct stat *st) { return stat(path, st); }
int fstat(int fd, struct stat *st) { return __sys_fstat(fd, st); }
int mkdirat(int dirfd, const char *path, mode_t mode) { return __sys_mkdirat(dirfd, path, mode); }
int mkdir(const char *path, mode_t mode) { return mkdirat(AT_FDCWD, path, mode); }

pid_t waitpid(pid_t pid, int *status, int options)
{
    return __sys_wait4(pid, status, options, NULL);
}

pid_t wait(int *status) { return waitpid(-1, status, 0); }

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    return (void *)__sys_mmap(addr, len, prot, flags, fd, off);
}

int munmap(void *addr, size_t len) { return __sys_munmap(addr, len); }
int poll(struct pollfd *fds, nfds_t n, int timeout_ms) { return __sys_poll(fds, n, timeout_ms); }
int uname(struct utsname *u) { return __sys_uname(u); }
int reboot(int how) { return __sys_reboot(how); }

ssize_t getrandom(void *buf, size_t len, unsigned int flags)
{
    return __sys_getrandom(buf, len, flags);
}

int getentropy(void *buf, size_t len)
{
    unsigned char *p = buf;

    if (len > 256) {
        errno = EIO;
        return -1;
    }
    while (len) {
        ssize_t r = getrandom(p, len, 0);
        if (r <= 0)
            return -1;
        p += r;
        len -= (size_t)r;
    }
    return 0;
}
