#ifndef _SYS_SOCKET_H
#define _SYS_SOCKET_H
#include <n2d/abi.h>
#include <sys/types.h>
typedef unsigned int socklen_t;
typedef unsigned short sa_family_t;
struct sockaddr {
    sa_family_t sa_family;
    char sa_data[14];
};
#define AF_UNSPEC 0
#define AF_LOCAL N2D_AF_LOCAL
#define AF_UNIX N2D_AF_LOCAL
#define AF_INET N2D_AF_INET
#define PF_INET N2D_AF_INET
#define SOCK_STREAM N2D_SOCK_STREAM
#define SOCK_DGRAM N2D_SOCK_DGRAM
#define SOL_SOCKET N2D_SOL_SOCKET
#define SO_REUSEADDR N2D_SO_REUSEADDR
#define SO_ERROR N2D_SO_ERROR
#define SHUT_RD N2D_SHUT_RD
#define SHUT_WR N2D_SHUT_WR
#define SHUT_RDWR N2D_SHUT_RDWR
int socket(int domain, int type, int protocol);
int bind(int fd, const struct sockaddr *addr, socklen_t len);
int listen(int fd, int backlog);
int accept(int fd, struct sockaddr *addr, socklen_t *len);
int connect(int fd, const struct sockaddr *addr, socklen_t len);
int getsockname(int fd, struct sockaddr *addr, socklen_t *len);
int getpeername(int fd, struct sockaddr *addr, socklen_t *len);
ssize_t send(int fd, const void *buf, size_t n, int flags);
ssize_t recv(int fd, void *buf, size_t n, int flags);
ssize_t sendto(int fd, const void *buf, size_t n, int flags, const struct sockaddr *addr, socklen_t len);
ssize_t recvfrom(int fd, void *buf, size_t n, int flags, struct sockaddr *addr, socklen_t *len);
int setsockopt(int fd, int level, int name, const void *val, socklen_t len);
int getsockopt(int fd, int level, int name, void *val, socklen_t *len);
int shutdown(int fd, int how);
#endif
