#ifndef _SYS_UN_H
#define _SYS_UN_H
/* Local sockets: names are not files (kernel/docs/VFS.md). Pass sizeof (struct sockaddr_un). */
#include <sys/socket.h>
struct sockaddr_un {        /* same layout as struct n2d_sockaddr_un */
    sa_family_t sun_family;
    char sun_path[30];
};
/* Ours: pass an open descriptor over a connected local socket. */
int sendfd(int sock, int fd);
int recvfd(int sock);
#endif
