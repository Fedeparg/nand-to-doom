#ifndef _SYS_WAIT_H
#define _SYS_WAIT_H
#include <n2d/abi.h>
#include <sys/types.h>
#define WNOHANG N2D_WNOHANG
#define WIFEXITED(s) (((s) & 0x7f) == 0)
#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define WIFSIGNALED(s) (((s) & 0x7f) != 0 && ((s) & 0x7f) != 0x7f)
#define WTERMSIG(s) ((s) & 0x7f)
#define WIFSTOPPED(s) (((s) & 0xff) == 0x7f)
#define WSTOPSIG(s) WEXITSTATUS(s)
pid_t wait(int *status);
pid_t waitpid(pid_t pid, int *status, int options);
#endif
