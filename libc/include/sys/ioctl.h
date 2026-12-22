#ifndef _SYS_IOCTL_H
#define _SYS_IOCTL_H
#include <n2d/abi.h>
struct winsize {
    unsigned short ws_row;
    unsigned short ws_col;
};
#define TIOCGWINSZ N2D_IOC_TTY_GETSIZE
int ioctl(int fd, unsigned long req, ...);
#endif
