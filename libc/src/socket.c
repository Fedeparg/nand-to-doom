#include <sys/socket.h>
#include <netinet/in.h>
#include "sys.h"

typedef char check_sockaddr_size[(sizeof(struct sockaddr_in) == 16) ? 1 : -1];

int socket(int domain, int type, int protocol) { return __sys_socket(domain, type, protocol); }
int bind(int fd, const struct sockaddr *a, socklen_t len) { return __sys_bind(fd, a, len); }
int listen(int fd, int backlog) { return __sys_listen(fd, backlog); }
int accept(int fd, struct sockaddr *a, socklen_t *len) { return __sys_accept(fd, a, len); }
int connect(int fd, const struct sockaddr *a, socklen_t len) { return __sys_connect(fd, a, len); }
int getsockname(int fd, struct sockaddr *a, socklen_t *len) { return __sys_getsockname(fd, a, len); }
int getpeername(int fd, struct sockaddr *a, socklen_t *len) { return __sys_getpeername(fd, a, len); }
int shutdown(int fd, int how) { return __sys_shutdown(fd, how); }

ssize_t sendto(int fd, const void *buf, size_t n, int flags, const struct sockaddr *a, socklen_t len)
{
    return __sys_sendto(fd, buf, n, flags, a, len);
}

ssize_t recvfrom(int fd, void *buf, size_t n, int flags, struct sockaddr *a, socklen_t *len)
{
    return __sys_recvfrom(fd, buf, n, flags, a, len);
}

ssize_t send(int fd, const void *buf, size_t n, int flags)
{
    return sendto(fd, buf, n, flags, NULL, 0);
}

ssize_t recv(int fd, void *buf, size_t n, int flags)
{
    return recvfrom(fd, buf, n, flags, NULL, NULL);
}

int setsockopt(int fd, int level, int name, const void *val, socklen_t len)
{
    return __sys_setsockopt(fd, level, name, val, len);
}

int getsockopt(int fd, int level, int name, void *val, socklen_t *len)
{
    return __sys_getsockopt(fd, level, name, val, len);
}
