/* Deliberate crashes, so that the panic paths can be tested. Linked only into
 * kernel-crash.elf, which exists for those tests; every other kernel has
 * crash_none.c instead, and no process can take it down this way.
 *
 * In a directory of its own: whoever builds the kernel from every C file in
 * kernel/ (mk/world.mk) gets crash_none.c, and not both. */
#include "../proc.h"

int crash_request(const char *how);

static u32 eat_stack(u32 n)
{
    volatile u32 a[64];
    a[n % 64] = n;
    return n == 0xffffffffu ? 0 : eat_stack(n + 1) + a[n % 64];
}

int crash_request(const char *how)
{
    if (str_eq(how, "panic")) panic("requested by pid %d", cur->pid);
    if (str_eq(how, "fault")) mmio_w32(0xfffffff0u, 1);
    if (str_eq(how, "overflow")) return (int)eat_stack(0);
    return -N2D_EINVAL;
}
