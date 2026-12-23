/* Raw system calls (syscalls.S). Failures return -1 and set errno, except
 * __sys_brk, which returns the resulting break. */
#ifndef N2D_SYS_H
#define N2D_SYS_H
#include <stddef.h>
#include <stdint.h>

long __sys_getcwd(char *buf, size_t size);
int __sys_dup(int fd);
int __sys_dup3(int fd, int newfd, int flags);
int __sys_fcntl(int fd, int cmd, long arg);
int __sys_ioctl(int fd, unsigned long req, void *arg);
int __sys_mkdirat(int dirfd, const char *path, unsigned int mode);
int __sys_unlinkat(int dirfd, const char *path, int flags);
int __sys_renameat(int olddirfd, const char *from, int newdirfd, const char *to);
int __sys_ftruncate(int fd, long len);
int __sys_chdir(const char *path);
int __sys_openat(int dirfd, const char *path, int flags, unsigned int mode);
int __sys_close(int fd);
int __sys_pipe2(int *fds, int flags);
long __sys_getdents64(int fd, void *buf, size_t n);
long __sys_lseek(int fd, long off, int whence);
long __sys_read(int fd, void *buf, size_t n);
long __sys_write(int fd, const void *buf, size_t n);
int __sys_fstatat(int dirfd, const char *path, void *st, int flags);
int __sys_fstat(int fd, void *st);
int __sys_fsync(int fd);
void __sys_exit(int status);
void __sys_exit_group(int status);
int __sys_nanosleep(const void *req, void *rem);
int __sys_clock_gettime(int id, void *ts);
int __sys_kill(int pid, int sig);
int __sys_sigaction(int sig, const void *act, void *old);
int __sys_sigprocmask(int how, const unsigned int *set, unsigned int *old);
void __sys_sigreturn(void);
int __sys_uname(void *buf);
int __sys_getpid(void);
int __sys_getppid(void);
int __sys_socket(int domain, int type, int protocol);
int __sys_bind(int fd, const void *addr, unsigned int len);
int __sys_listen(int fd, int backlog);
int __sys_accept(int fd, void *addr, unsigned int *len);
int __sys_connect(int fd, const void *addr, unsigned int len);
int __sys_getsockname(int fd, void *addr, unsigned int *len);
int __sys_getpeername(int fd, void *addr, unsigned int *len);
long __sys_sendto(int fd, const void *buf, size_t n, int flags, const void *addr, unsigned int len);
long __sys_recvfrom(int fd, void *buf, size_t n, int flags, void *addr, unsigned int *len);
int __sys_setsockopt(int fd, int level, int name, const void *val, unsigned int len);
int __sys_getsockopt(int fd, int level, int name, void *val, unsigned int *len);
int __sys_shutdown(int fd, int how);
uintptr_t __sys_brk(uintptr_t addr);
int __sys_munmap(void *addr, size_t len);
int __sys_execve(const char *path, char *const *argv, char *const *envp);
long __sys_mmap(void *addr, size_t len, int prot, int flags, int fd, long off);
int __sys_wait4(int pid, int *status, int options, void *rusage);
long __sys_getrandom(void *buf, size_t len, unsigned int flags);
int __sys_fork(void);
int __sys_poll(void *fds, unsigned int n, int timeout_ms);
int __sys_sync(void);
int __sys_reboot(int how);
int __sys_shm_create(size_t bytes);
int __sys_openpty(int *fds, const unsigned int *size);
int __sys_linkat(int olddirfd, const char *from, int newdirfd, const char *to, int flags);
int __sys_fchmodat(int dirfd, const char *path, unsigned int mode, int flags);
int __sys_utimensat(int dirfd, const char *path, const void *times, int flags);
int __sys_statfs(const char *path, void *st);
int __sys_procinfo(int index, void *info);
#endif
