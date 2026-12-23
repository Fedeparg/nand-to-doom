/* Minimal private runtime for user/mini: raw system calls only. Not libc. */
#ifndef MINI_H
#define MINI_H

#include <n2d/abi.h>
#include "../../kernel/types.h"

int syscall6(u32 n, u32 a, u32 b, u32 c, u32 d, u32 e, u32 f);
void sig_restorer(void);
void dprint(int fd, const char *fmt, ...);
int snprint(char *buf, u32 size, const char *fmt, ...);

void *memcpy(void *d, const void *s, u32 n);
void *memset(void *d, int c, u32 n);
int memcmp(const void *a, const void *b, u32 n);
u32 str_len(const char *s);
int str_eq(const char *a, const char *b);

#define SC0(n) syscall6(n, 0, 0, 0, 0, 0, 0)
#define SC1(n, a) syscall6(n, (u32)(a), 0, 0, 0, 0, 0)
#define SC2(n, a, b) syscall6(n, (u32)(a), (u32)(b), 0, 0, 0, 0)
#define SC3(n, a, b, c) syscall6(n, (u32)(a), (u32)(b), (u32)(c), 0, 0, 0)
#define SC4(n, a, b, c, d) syscall6(n, (u32)(a), (u32)(b), (u32)(c), (u32)(d), 0, 0)
#define SC6(n, a, b, c, d, e, f) syscall6(n, (u32)(a), (u32)(b), (u32)(c), (u32)(d), (u32)(e), (u32)(f))

/* All return -errno on failure. */
static inline int sys_open(const char *p, u32 flags) { return SC4(SYS_openat, N2D_AT_FDCWD, p, flags, 0644); }
static inline int sys_close(int fd) { return SC1(SYS_close, fd); }
static inline int sys_read(int fd, void *b, u32 n) { return SC3(SYS_read, fd, b, n); }
static inline int sys_write(int fd, const void *b, u32 n) { return SC3(SYS_write, fd, b, n); }
static inline int sys_lseek(int fd, int off, int wh) { return SC3(SYS_lseek, fd, off, wh); }
static inline int sys_dup(int fd) { return SC1(SYS_dup, fd); }
static inline int sys_dup3(int fd, int nfd, u32 fl) { return SC3(SYS_dup3, fd, nfd, fl); }
static inline int sys_fcntl(int fd, int c, u32 a) { return SC3(SYS_fcntl, fd, c, a); }
static inline int sys_ioctl(int fd, u32 c, u32 a) { return SC3(SYS_ioctl, fd, c, a); }
static inline int sys_pipe2(int *fds, u32 fl) { return SC2(SYS_pipe2, fds, fl); }
static inline int sys_fork(void) { return SC0(SYS_fork); }
static inline int sys_execve(const char *p, char **av, char **ev) { return SC3(SYS_execve, p, av, ev); }
static inline int sys_wait4(int pid, int *st, u32 op) { return SC4(SYS_wait4, pid, st, op, 0); }
static inline int sys_getpid(void) { return SC0(SYS_getpid); }
static inline int sys_getppid(void) { return SC0(SYS_getppid); }
static inline int sys_kill(int pid, int sig) { return SC2(SYS_kill, pid, sig); }
static inline int sys_chdir(const char *p) { return SC1(SYS_chdir, p); }
static inline int sys_getcwd(char *b, u32 n) { return SC2(SYS_getcwd, b, n); }
static inline int sys_mkdir(const char *p) { return SC3(SYS_mkdirat, N2D_AT_FDCWD, p, 0755); }
static inline int sys_unlink(const char *p) { return SC3(SYS_unlinkat, N2D_AT_FDCWD, p, 0); }
static inline int sys_rmdir(const char *p) { return SC3(SYS_unlinkat, N2D_AT_FDCWD, p, N2D_AT_REMOVEDIR); }
static inline int sys_rename(const char *a, const char *b) { return SC4(SYS_renameat, N2D_AT_FDCWD, a, N2D_AT_FDCWD, b); }
static inline int sys_stat(const char *p, struct n2d_stat *s) { return SC4(SYS_fstatat, N2D_AT_FDCWD, p, s, 0); }
static inline int sys_fstat(int fd, struct n2d_stat *s) { return SC2(SYS_fstat, fd, s); }
static inline int sys_getdents(int fd, void *b, u32 n) { return SC3(SYS_getdents64, fd, b, n); }
static inline u32 sys_brk(u32 a) { return (u32)SC1(SYS_brk, a); }
static inline u32 sys_mmap(u32 a, u32 len, u32 prot, u32 fl, int fd, u32 off) { return (u32)SC6(SYS_mmap, a, len, prot, fl, fd, off); }
static inline int sys_munmap(u32 a, u32 len) { return SC2(SYS_munmap, a, len); }
static inline int sys_poll(struct n2d_pollfd *p, u32 n, int ms) { return SC3(SYS_poll, p, n, ms); }
static inline int sys_clock(int c, struct n2d_timespec *t) { return SC2(SYS_clock_gettime, c, t); }
static inline int sys_nanosleep(const struct n2d_timespec *t, struct n2d_timespec *r) { return SC2(SYS_nanosleep, t, r); }
static inline int sys_sigaction(int s, const struct n2d_sigaction *a, struct n2d_sigaction *o) { return SC3(SYS_sigaction, s, a, o); }
static inline int sys_sigprocmask(int h, const u32 *s, u32 *o) { return SC3(SYS_sigprocmask, h, s, o); }
static inline int sys_shm(u32 n) { return SC1(SYS_shm_create, n); }
static inline int sys_openpty(int *fds, const u32 *size) { return SC2(SYS_openpty, fds, size); }
void sys_exit(int code);

int msleep(u32 ms);
int on_signal(int sig, void (*fn)(int), u32 mask);  /* fn may be SIG_DFL/IGN cast */
u32 now_ms(void);

#define IS_ERR(v) ((u32)(v) >= 0xfffff001u)
#define WEXITED(st) (((st) & 0x7f) == 0)
#define WCODE(st) (((st) >> 8) & 0xff)
#define WSIG(st) ((st) & 0x7f)

#endif
