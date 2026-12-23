/* What an embedder gives to the n2net TCP/IP stack. The stack has no global
 * state, never blocks and never calls anything else outside itself (besides
 * memcpy, memmove, memset and memcmp). */
#ifndef N2NET_PORT_H
#define N2NET_PORT_H

#include <stddef.h>
#include <stdint.h>

struct n2net_sock;

struct n2net_port {
    void *ctx;                  /* passed to every callback */
    /* Send one Ethernet frame (14..1514 bytes, no FCS). Must not call back into the stack. */
    void (*tx)(void *ctx, const void *frame, uint32_t len);
    /* Monotonic milliseconds; may wrap around. */
    uint32_t (*now_ms)(void *ctx);
    void *(*alloc)(void *ctx, uint32_t size);   /* NULL when out of memory */
    void (*free)(void *ctx, void *p);
    uint32_t (*random)(void *ctx);
    /* Something about the socket changed (data, space, state, error): retry
     * what returned N2NET_EAGAIN. s == NULL: a ping, a DNS query or the
     * interface configuration changed. Must not call back into the stack. */
    void (*wakeup)(void *ctx, struct n2net_sock *s);
};

#endif
