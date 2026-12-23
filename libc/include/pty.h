#ifndef _PTY_H
#define _PTY_H
/* A pseudo-terminal: fds[0] is the master, fds[1] the terminal. size: {columns, rows} or NULL. */
int openpty_n2d(int fds[2], const unsigned int size[2]);
/* fd becomes the controlling terminal (on = 1), or the process has none (on = 0). */
int tty_control(int fd, int on);
#endif
