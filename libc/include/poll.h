#ifndef _POLL_H
#define _POLL_H
#include <n2d/abi.h>
typedef unsigned int nfds_t;
struct pollfd {             /* same layout as struct n2d_pollfd */
    int fd;
    short events;
    short revents;
};
#define POLLIN N2D_POLLIN
#define POLLOUT N2D_POLLOUT
#define POLLERR N2D_POLLERR
#define POLLHUP N2D_POLLHUP
#define POLLNVAL N2D_POLLNVAL
int poll(struct pollfd *fds, nfds_t n, int timeout_ms);
#endif
