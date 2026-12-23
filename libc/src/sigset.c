#include <signal.h>
#include <errno.h>

int sigemptyset(sigset_t *set)
{
    *set = 0;
    return 0;
}

int sigfillset(sigset_t *set)
{
    *set = ~0U;
    return 0;
}

static int bit(int sig, sigset_t *mask)
{
    if (sig < 1 || sig >= NSIG) {
        errno = EINVAL;
        return -1;
    }
    *mask = 1U << (sig - 1);
    return 0;
}

int sigaddset(sigset_t *set, int sig)
{
    sigset_t m;
    if (bit(sig, &m))
        return -1;
    *set |= m;
    return 0;
}

int sigdelset(sigset_t *set, int sig)
{
    sigset_t m;
    if (bit(sig, &m))
        return -1;
    *set &= ~m;
    return 0;
}

int sigismember(const sigset_t *set, int sig)
{
    sigset_t m;
    if (bit(sig, &m))
        return -1;
    return (*set & m) != 0;
}
