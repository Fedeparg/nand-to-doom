#ifndef _SYS_IOCTL_H
#define _SYS_IOCTL_H
#include <n2d/abi.h>
struct winsize {
    unsigned short ws_row;
    unsigned short ws_col;
    unsigned short ws_xpixel;
    unsigned short ws_ypixel;
};
/* A libc request, translated by ioctl() into N2D_IOC_TTY_GETSIZE, whose own
 * argument is unsigned int[2] {columns, rows} (kernel/docs/VFS.md). */
#define TIOCGWINSZ 0x5413
/* Same for TIOCSWINSZ and N2D_IOC_TTY_SETSIZE. */
#define TIOCSWINSZ 0x5414
int ioctl(int fd, unsigned long req, ...);
#endif
