/* In place of crash/crash.c in every kernel but the one for the tests of the
 * panic paths: writing to /dev/kstat asks for nothing. */
#include "kernel.h"

int crash_request(const char *how);

int crash_request(const char *how)
{
    (void)how;
    return -N2D_EINVAL;
}
