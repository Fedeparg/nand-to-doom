#include <errno.h>
#include <unistd.h>
#include <stdint.h>
#include "sys.h"

static uintptr_t cur;

static uintptr_t current(void)
{
    if (!cur)
        cur = __sys_brk(0);
    return cur;
}

int brk(void *addr)
{
    uintptr_t want = (uintptr_t)addr, got = __sys_brk(want);

    cur = got;
    if (got != want) {
        errno = ENOMEM;
        return -1;
    }
    return 0;
}

void *sbrk(ptrdiff_t incr)
{
    uintptr_t old = current();

    if (incr) {
        if (incr > 0 ? old + (uintptr_t)incr < old : old < (uintptr_t)-incr) {
            errno = ENOMEM;
            return (void *)-1;
        }
        if (brk((void *)(old + (uintptr_t)incr)))
            return (void *)-1;
    }
    return (void *)old;
}
