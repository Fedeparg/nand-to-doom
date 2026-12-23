#include <pty.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/un.h>
#include "sys.h"

typedef char check_sockaddr_un_size[(sizeof(struct sockaddr_un) == 32) ? 1 : -1];

int openpty_n2d(int fds[2], const unsigned int size[2]) { return __sys_openpty(fds, size); }
int tty_control(int fd, int on) { return ioctl(fd, N2D_IOC_TTY_CONTROL, on); }
int shm_create(size_t len) { return __sys_shm_create(len); }
int sendfd(int sock, int fd) { return ioctl(sock, N2D_IOC_SENDFD, fd); }
int recvfd(int sock) { return ioctl(sock, N2D_IOC_RECVFD, 0); }
