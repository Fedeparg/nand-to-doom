/* Random operations applied to n2fs and the model at the same time. Host only. */
#ifndef DRIVER_H
#define DRIVER_H

#include "model.h"

struct profile {
    const char *name;
    uint32_t sectors;              /* volume size */
    uint32_t inodes, journal, cache;
    uint32_t max_nodes;            /* the generator deletes more when above */
    uint32_t max_write;            /* bytes per write */
    uint32_t max_off;              /* file offsets */
    uint32_t sync_pct;             /* chance of a sync per operation */
    uint32_t fill_pct;             /* extra weight of writes: 0..100 */
};

struct world {
    struct ramdev dev;
    struct n2fs_port port;
    struct n2fs *fs;
    struct model m;
    struct rng rng;
    const struct profile *p;
    unsigned long ops, enospc;
    unsigned long count[16], failed[16];
    int *held;                     /* nodes held by the driver */
    int nheld;
    int last;                      /* last regular file used */
    int synced;                    /* the last step was a successful sync */
    const char *hostdir;           /* mirror every step in this host directory */
    unsigned long hostops;
    char what[700];                /* the last operation, for messages */
    uint8_t *wbuf, *rbuf;
};

void w_init(struct world *w, const struct profile *p, uint64_t seed);
void w_mount(struct world *w);
void w_step(struct world *w);
void w_release_all(struct world *w);
void w_verify(struct world *w);    /* full comparison */
void w_free(struct world *w);
extern const char *const op_names[16];

/* host.c */
void host_begin(struct world *w);
void host_op(struct world *w, int op, long expected, int node, int dir, const char *name, int len, int dir2,
             const char *name2, int len2, uint32_t off, uint32_t n, uint32_t mode);
void host_compare(struct world *w);

enum { OP_CREATE, OP_MKDIR, OP_SYMLINK, OP_LINK, OP_UNLINK, OP_RMDIR, OP_RENAME, OP_WRITE, OP_READ, OP_TRUNC,
       OP_SETATTR, OP_LOOKUP, OP_HOLD, OP_RELEASE, OP_SYNC, OP_COUNT };
#endif
