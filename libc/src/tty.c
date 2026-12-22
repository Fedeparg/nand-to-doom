#include <errno.h>
#include <unistd.h>
#include <termios.h>
#include <stdint.h>
#include <n2d/abi.h>
#include "sys.h"

/* The buffer is only there so that a kernel which takes 0x5401 for another
 * request (Linux TCGETS under qemu-user) writes somewhere harmless. */
int isatty(int fd)
{
    unsigned int scratch[32];

    if (__sys_ioctl(fd, N2D_IOC_TTY_GETMODE, scratch) >= 0)
        return 1;
    errno = ENOTTY;
    return 0;
}

int tcgetattr(int fd, struct termios *t)
{
    unsigned int scratch[32];
    int mode = __sys_ioctl(fd, N2D_IOC_TTY_GETMODE, scratch), i;

    if (mode < 0)
        return -1;
    t->c_iflag = t->c_oflag = t->c_cflag = 0;
    t->c_lflag = 0;
    if (!(mode & N2D_TTY_RAW))
        t->c_lflag |= ICANON | ISIG;
    if (!(mode & N2D_TTY_NOECHO))
        t->c_lflag |= ECHO;
    for (i = 0; i < NCCS; i++)
        t->c_cc[i] = 0;
    t->c_cc[VMIN] = 1;
    return 0;
}

int tcsetattr(int fd, int actions, const struct termios *t)
{
    unsigned long mode = 0;

    (void)actions;
    if (!(t->c_lflag & ICANON))
        mode |= N2D_TTY_RAW;
    if (!(t->c_lflag & ECHO))
        mode |= N2D_TTY_NOECHO;
    return __sys_ioctl(fd, N2D_IOC_TTY_SETMODE, (void *)(uintptr_t)mode) < 0 ? -1 : 0;
}

void cfmakeraw(struct termios *t)
{
    t->c_lflag &= ~(tcflag_t)(ICANON | ECHO | ISIG);
}
