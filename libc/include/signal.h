#ifndef _SIGNAL_H
#define _SIGNAL_H
#include <n2d/abi.h>
#include <sys/types.h>
typedef int sig_atomic_t;
typedef unsigned int sigset_t;
typedef void (*sighandler_t)(int);
struct sigaction {          /* same layout as struct n2d_sigaction */
    void (*sa_handler)(int);
    sigset_t sa_mask;
    unsigned int sa_flags;
    void (*sa_restorer)(void);
};
#define SIG_DFL ((void (*)(int))N2D_SIG_DFL)
#define SIG_IGN ((void (*)(int))N2D_SIG_IGN)
#define SIG_ERR ((void (*)(int))-1)
#define SIG_BLOCK N2D_SIG_BLOCK
#define SIG_UNBLOCK N2D_SIG_UNBLOCK
#define SIG_SETMASK N2D_SIG_SETMASK
#define NSIG N2D_NSIG
#define SIGWINCH N2D_SIGWINCH
#define SIGTSTP N2D_SIGTSTP
#define SIGSTOP N2D_SIGSTOP
#define SIGCONT N2D_SIGCONT
#define SIGCHLD N2D_SIGCHLD
#define SIGTERM N2D_SIGTERM
#define SIGALRM N2D_SIGALRM
#define SIGPIPE N2D_SIGPIPE
#define SIGUSR2 N2D_SIGUSR2
#define SIGSEGV N2D_SIGSEGV
#define SIGUSR1 N2D_SIGUSR1
#define SIGKILL N2D_SIGKILL
#define SIGFPE N2D_SIGFPE
#define SIGBUS N2D_SIGBUS
#define SIGABRT N2D_SIGABRT
#define SIGTRAP N2D_SIGTRAP
#define SIGILL N2D_SIGILL
#define SIGQUIT N2D_SIGQUIT
#define SIGINT N2D_SIGINT
#define SIGHUP N2D_SIGHUP

void (*signal(int sig, void (*handler)(int)))(int);
int raise(int sig);
int kill(pid_t pid, int sig);
int sigaction(int sig, const struct sigaction *act, struct sigaction *old);
int sigprocmask(int how, const sigset_t *set, sigset_t *old);
int sigemptyset(sigset_t *set);
int sigfillset(sigset_t *set);
int sigaddset(sigset_t *set, int sig);
int sigdelset(sigset_t *set, int sig);
int sigismember(const sigset_t *set, int sig);
#endif
