#ifndef _UNISTD_H
#define _UNISTD_H
#include <stddef.h>
#include <n2d/abi.h>
#include <sys/types.h>
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif
#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4
extern char **environ;
ssize_t read(int fd, void *buf, size_t n);
ssize_t write(int fd, const void *buf, size_t n);
int close(int fd);
off_t lseek(int fd, off_t off, int whence);
int dup(int fd);
int dup2(int fd, int newfd);
int pipe(int fds[2]);
pid_t fork(void);
int execve(const char *path, char *const argv[], char *const envp[]);
int execv(const char *path, char *const argv[]);
int execvp(const char *file, char *const argv[]);
int execl(const char *path, const char *arg, ...);
int execlp(const char *file, const char *arg, ...);
void _exit(int status);
pid_t getpid(void);
pid_t getppid(void);
int chdir(const char *path);
char *getcwd(char *buf, size_t size);
int unlink(const char *path);
int link(const char *from, const char *to);
int linkat(int olddirfd, const char *from, int newdirfd, const char *to, int flags);
int rmdir(const char *path);
int access(const char *path, int mode);
int isatty(int fd);
int ftruncate(int fd, off_t len);
int fsync(int fd);
void sync(void);
unsigned int sleep(unsigned int seconds);
int usleep(useconds_t usec);
int brk(void *addr);
void *sbrk(ptrdiff_t incr);
int getentropy(void *buf, size_t len);
extern char *optarg;
extern int optind, opterr, optopt;
int getopt(int argc, char *const argv[], const char *optstring);
#endif
