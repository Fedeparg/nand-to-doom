#ifndef _TERMIOS_H
#define _TERMIOS_H
/* Minimal terminal control over the N2D_IOC_TTY_* ioctls: only ICANON and ECHO mean anything. */
#include <n2d/abi.h>
typedef unsigned int tcflag_t;
typedef unsigned char cc_t;
#define NCCS 8
struct termios {
    tcflag_t c_iflag, c_oflag, c_cflag, c_lflag;
    cc_t c_cc[NCCS];
};
#define ICANON 0x02
#define ECHO 0x08
#define ISIG 0x01
#define VMIN 0
#define VTIME 1
#define TCSANOW 0
#define TCSADRAIN 1
#define TCSAFLUSH 2
int tcgetattr(int fd, struct termios *t);
int tcsetattr(int fd, int actions, const struct termios *t);
void cfmakeraw(struct termios *t);
#endif
