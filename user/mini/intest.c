/* Prints input events until Escape is released (tests/kernel/run.py). */
#include "mini.h"

int main(void);
int main(void)
{
    u32 ev[8];
    struct n2d_pollfd p;
    int fd = sys_open("/dev/input", N2D_O_RDONLY | N2D_O_NONBLOCK), n, i;

    if (fd < 0) {
        dprint(1, "intest: no input device: %d\n", fd);
        return 1;
    }
    p.fd = fd;
    p.events = N2D_POLLIN;
    for (;;) {
        if (sys_poll(&p, 1, 10000) != 1) {
            dprint(1, "intest: timeout\n");
            return 1;
        }
        n = sys_read(fd, ev, sizeof ev);
        if (n <= 0 || n % 4) {
            dprint(1, "intest: read gave %d\n", n);
            return 1;
        }
        for (i = 0; i < n / 4; i++) {
            dprint(1, "event %08x\n", ev[i]);
            if (ev[i] == (((u32)N2D_EV_KEY_UP << 24) | 0x29)) {
                dprint(1, "intest: done, read again: %d\n", sys_read(fd, ev, 4));
                return 0;
            }
        }
    }
}
