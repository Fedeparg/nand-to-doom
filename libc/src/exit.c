#include <stdlib.h>
#include <errno.h>
#include <unistd.h>
#include "libc_impl.h"

#define MAXATEXIT 64

static void (*handlers[MAXATEXIT])(void);
static int nhandlers;
void (*__stdio_exit_hook)(void);

int atexit(void (*fn)(void))
{
    if (nhandlers == MAXATEXIT)
        return -1;
    handlers[nhandlers++] = fn;
    return 0;
}

void exit(int status)
{
    while (nhandlers)
        handlers[--nhandlers]();
    if (__stdio_exit_hook)
        __stdio_exit_hook();
    _Exit(status);
}
