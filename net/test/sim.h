/* A simulated network for host tests: up to two stacks on an unreliable link,
 * in virtual time, reproducible from one seed. */
#ifndef SIM_H
#define SIM_H

#include "../n2net_int.h"
#include <stdio.h>
#include <stdlib.h>

struct link_cfg {
    unsigned loss, dup, reorder, corrupt;   /* per 1000 frames */
    unsigned delay_ms, jitter_ms;           /* reordered frames get jitter on top */
    unsigned kbps, queue;                   /* 0 = unlimited; frames waiting to be sent */
    /* A router on the way with this MTU (0 = none, else at least 68) cuts longer IP packets.
     * Loss and corruption strike a packet once, before it, or the loss of a segment would
     * grow with the number of pieces; the rest, and piece_loss, strike each piece. */
    unsigned mtu, piece_loss;
};

struct sim;
struct host {
    struct sim *sim;
    struct n2net *n;
    int id;
    unsigned allocs;            /* blocks alive */
    unsigned alloc_fail;        /* per 1000 */
    unsigned fail_at;           /* the allocation that will fail, once: 1 = the next; 0 = none */
    size_t live, peak;          /* bytes allocated now, and at most since somebody cleared it */
    uint32_t busy_until;        /* link rate */
    unsigned queued;
    unsigned wakeups;
};

struct frame {
    struct frame *next;
    uint32_t at, serial;
    int to;
    uint32_t len;
    uint8_t data[1520];
};

struct sim {
    uint32_t now, serial;
    uint64_t rng;
    struct link_cfg link;
    struct host h[2];
    struct frame *q;                        /* by time */
    unsigned sent, lost, corrupted;
    /* if set, sees frames for a host without a stack (h[i].n == NULL) */
    void (*tap)(struct sim *s, const uint8_t *f, uint32_t len);
    void *tap_ctx;
    uint64_t *trace;                        /* if set, a running hash of (time, sender, frame) of everything sent */
};

#define IP_A N2NET_IP(10, 0, 0, 1)
#define IP_B N2NET_IP(10, 0, 0, 2)

uint32_t rnd(struct sim *s);
void sim_init(struct sim *s, uint64_t seed, const struct link_cfg *l);
void sim_host(struct sim *s, int id, const struct n2net_config *c);     /* creates the stack */
void sim_two(struct sim *s, uint64_t seed, const struct link_cfg *l, const struct n2net_config *c);
void sim_free(struct sim *s);               /* also checks for leaks */
void sim_send(struct sim *s, int from, const void *f, uint32_t len);    /* put a frame on the link */
void sim_deliver(struct sim *s, int to, const void *data, uint32_t len);
int sim_step(struct sim *s, uint32_t until); /* to the next event; 0 = nothing before `until` */
void sim_run(struct sim *s, uint32_t ms);

extern int failures, checks;
extern const char *test_name;
#define CHECK(e) do { checks++; if (!(e)) { failures++; \
    printf("not ok %s: %s:%d: %s\n", test_name, __FILE__, __LINE__, #e); } } while (0)
#define EQ(a, b) do { long a_ = (long)(a), b_ = (long)(b); checks++; if (a_ != b_) { failures++; \
    printf("not ok %s: %s:%d: %s = %ld, wanted %ld\n", test_name, __FILE__, __LINE__, #a, a_, b_); } } while (0)

#endif
