/* Boundary between the socket system calls and a network stack: see
 * kernel/docs/VFS.md, "Sockets". All buffers are kernel memory. */
#ifndef K_NET_IF_H
#define K_NET_IF_H

#include "kernel.h"

struct ksock;                   /* owned by the stack */

/* No operation may sleep: anything that would block returns -N2D_EAGAIN and
 * the socket layer sleeps until the stack calls sock_wakeup(). */
struct netstack {
    int (*open)(int type, struct ksock **out);          /* N2D_SOCK_* */
    void (*close)(struct ksock *s);
    int (*bind)(struct ksock *s, const struct n2d_sockaddr_in *a);
    int (*listen)(struct ksock *s, int backlog);
    int (*accept)(struct ksock *s, struct ksock **out, struct n2d_sockaddr_in *peer);
    /* First call starts connecting; -EAGAIN until established, then 0. */
    int (*connect)(struct ksock *s, const struct n2d_sockaddr_in *a);
    /* to/from may be NULL */
    int (*send)(struct ksock *s, const void *buf, u32 n, const struct n2d_sockaddr_in *to);
    int (*recv)(struct ksock *s, void *buf, u32 n, struct n2d_sockaddr_in *from);
    /* Datagram sockets: up to n bytes, from off on, of what the next recv will give, which stays.
     * 0 = it is not that long, or there is none. */
    int (*peek)(struct ksock *s, u32 off, void *buf, u32 n);
    int (*shutdown)(struct ksock *s, int how);
    int (*getname)(struct ksock *s, int peer, struct n2d_sockaddr_in *a);
    int (*setopt)(struct ksock *s, int level, int name, int value);
    int (*getopt)(struct ksock *s, int level, int name, int *value);
    u32 (*poll)(struct ksock *s);                       /* N2D_POLL* bits */
};

void net_register(const struct netstack *ops);
void sock_wakeup(struct ksock *s);

/* System calls */
int sys_socket_k(u32 domain, u32 type, u32 proto);
int sys_bind_k(u32 fd, u32 uaddr, u32 len);
int sys_listen_k(u32 fd, int backlog);
int sys_accept_k(u32 fd, u32 uaddr, u32 ulen);
int sys_connect_k(u32 fd, u32 uaddr, u32 len);
int sys_getname_k(u32 fd, u32 uaddr, u32 ulen, int peer);
int sys_sendto_k(u32 fd, u32 ubuf, u32 n, u32 flags, u32 uaddr, u32 len);
int sys_recvfrom_k(u32 fd, u32 ubuf, u32 n, u32 flags, u32 uaddr, u32 ulen);
int sys_setsockopt_k(u32 fd, int level, int name, u32 uval, u32 len);
int sys_getsockopt_k(u32 fd, int level, int name, u32 uval, u32 ulen);
int sys_shutdown_k(u32 fd, int how);

/* AF_LOCAL (local.c); the callers in socket.c have checked is_local */
struct file;
int is_local(const struct file *f);
int local_socket(u32 type);
int local_bind(struct file *f, u32 uaddr, u32 len);
int local_listen(struct file *f, int backlog);
int local_accept(struct file *f);
int local_connect(struct file *f, u32 uaddr, u32 len);

/* Ethernet driver (netdev.c) for the stack's use */
struct netdev_ops {
    void (*rx)(const void *frame, u32 len);             /* interrupt context: must not sleep */
};
int netdev_init(const struct netdev_ops *ops, u8 mac[6]);   /* -ENODEV without a device */
void netdev_tx(const void *frame, u32 len);             /* 14..1514 bytes, synchronous */

#endif
