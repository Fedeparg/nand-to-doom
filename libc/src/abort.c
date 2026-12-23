#include <stdlib.h>
#include <signal.h>
#include <unistd.h>

void abort(void)
{
    kill(getpid(), SIGABRT);
    /* a handler returned, or the signal is ignored or blocked */
    _Exit(128 + SIGABRT);
}
