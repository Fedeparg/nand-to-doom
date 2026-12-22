#include <signal.h>
#include <errno.h>
#include <unistd.h>
#include "sys.h"
#include "libc_impl.h"

typedef char check_sigaction_size[(sizeof(long) != 4 || sizeof(struct sigaction) == 16) ? 1 : -1];

int kill(pid_t pid, int sig) { return __sys_kill(pid, sig); }
int raise(int sig) { return kill(getpid(), sig); }

int sigaction(int sig, const struct sigaction *act, struct sigaction *old)
{
    struct sigaction copy;

    if (act) {
        copy = *act;
        copy.sa_restorer = __sigreturn;
        act = &copy;
    }
    return __sys_sigaction(sig, act, old);
}

/* BSD semantics: the handler stays installed. */
void (*signal(int sig, void (*handler)(int)))(int)
{
    struct sigaction act, old;

    act.sa_handler = handler;
    act.sa_mask = 0;
    act.sa_flags = 0;
    act.sa_restorer = 0;
    if (sigaction(sig, &act, &old))
        return SIG_ERR;
    return old.sa_handler;
}

int sigprocmask(int how, const sigset_t *set, sigset_t *old)
{
    return __sys_sigprocmask(how, set, old);
}
