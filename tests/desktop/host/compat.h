/* Included before everything else when the desktop is built for a Linux host. */
#ifndef COMPAT_H
#define COMPAT_H
#define _GNU_SOURCE
#include <stddef.h>
#include <sys/ioctl.h>
int shm_create(size_t len);
int sendfd(int sock, int fd);
int recvfd(int sock);
int openpty_n2d(int fds[2], const unsigned int size[2]);
int tty_control(int fd, int on);
/* stands for libc's own ioctl numbers in programs that look at the screen */
#define N2D_IOC_FB_GETMODE 1
#endif
