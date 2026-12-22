/* In-memory reference model of n2fs: a deliberately naive implementation of
 * docs/contracts/FS.md, including exact space accounting, so that ENOSPC and
 * the free counts can be compared exactly. Host only. */
#ifndef MODEL_H
#define MODEL_H

#include "testlib.h"

#define M_ROOT 0
#define M_SLOTS 340

struct mdata {                     /* file contents; immutable while shared */
    int refs;
    uint32_t size;
    uint32_t cap;
    uint8_t *bytes;                /* cap bytes; zero beyond size */
    uint8_t *mapped;               /* per block: allocated */
    uint32_t nmapped;              /* length of `mapped` in use */
};

struct mslot {
    int node;                      /* -1 = free */
    int len;
    const char *name;              /* interned, never freed before the end */
};
struct mpage {
    int nslots, live, bytes;
    struct mslot *slot;            /* M_SLOTS */
};

struct mnode {
    int used;
    uint32_t uid_;                 /* unique for the whole run */
    uint32_t mode, nlink, uid, gid, rdev;
    int64_t atime, mtime, ctime;
    int parent;                    /* directories */
    int holds;
    int orphan;                    /* no names left, held */
    struct mdata *data;            /* regular files, symlinks (target) */
    int npages;
    struct mpage *pages;
    uint32_t blocks;
    uint32_t ino;                  /* number that n2fs chose */
};

struct model {
    struct mnode *n;
    int cap;
    uint32_t total_blocks, free_blocks, total_inodes, free_inodes;
    uint32_t next_uid;
    int64_t clock;
    /* called after every separately committed piece of a write but the last */
    void (*piece)(void *ctx);
    void *piece_ctx;
};

void m_init(struct model *m, int cap, uint32_t blocks, uint32_t inodes, int64_t now);
void m_free(struct model *m);
void m_clone(struct model *dst, const struct model *src);   /* compact: only for comparing */
void m_thaw(struct model *m);                               /* make a clone modifiable */

int m_lookup(struct model *m, int dir, const char *name, int len);   /* node or -errno */
int m_create(struct model *m, int dir, const char *name, int len, uint32_t mode, uint32_t uid, uint32_t gid,
             uint32_t rdev, const char *target, int tlen);           /* node or -errno */
int m_link(struct model *m, int node, int dir, const char *name, int len);
int m_remove(struct model *m, int dir, const char *name, int len, int want_dir);
int m_rename(struct model *m, int od, const char *on, int ol, int nd, const char *nn, int nl);
long m_write(struct model *m, int node, uint32_t off, const uint8_t *buf, uint32_t n);
long m_read(struct model *m, int node, uint32_t off, uint8_t *buf, uint32_t n);
int m_truncate(struct model *m, int node, uint32_t size);
void m_hold(struct model *m, int node);
void m_release(struct model *m, int node);
void m_set_bytes(struct model *m, int node, const uint8_t *bytes);  /* same size */
int m_is_dir(const struct model *m, int node);
int m_is_reg(const struct model *m, int node);

/* Compare the reachable tree of `fs` with the model: names, order, all
 * attributes, contents, statfs. Returns NULL or a description of the first difference.
 * `data_ok` (may be NULL) replaces the exact comparison of contents. */
typedef int (*data_check)(void *ctx, int node, const uint8_t *got, uint32_t size);
const char *m_compare(struct model *m, struct n2fs *fs, int recovered, data_check data_ok, void *ctx);

#endif
