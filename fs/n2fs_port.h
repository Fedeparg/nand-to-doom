/* What the embedder of the n2fs library provides. The core uses nothing else. */
#ifndef N2FS_PORT_H
#define N2FS_PORT_H

#include <stddef.h>
#include <stdint.h>

/* The four memory functions every freestanding target has (libc/rt). */
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);

#define N2FS_SECTOR_SIZE 512u

/* All callbacks get `ctx`. They must not call back into the library.
 * Sector numbers are relative to the start of the file-system region;
 * the library never passes a range outside [0, sectors). */
struct n2fs_port {
    void *ctx;
    uint32_t sectors;              /* size of the region */

    /* Device: 0 or a negative errno. A write is durable once a later flush
     * has returned 0. `write` and `flush` may be NULL for read-only mounts. */
    int (*read)(void *ctx, uint32_t sector, uint32_t count, void *buf);
    int (*write)(void *ctx, uint32_t sector, uint32_t count, const void *buf);
    int (*flush)(void *ctx);

    /* Memory, aligned for any type; alloc returns NULL on failure.
     * The library allocates at mount time, and small nodes in n2fs_hold. */
    void *(*alloc)(void *ctx, size_t size);
    void (*free)(void *ctx, void *p);

    int64_t (*now)(void *ctx);     /* Unix time in seconds */

    /* Taken around every API call on a mounted instance. May be NULL. */
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
};

#endif
