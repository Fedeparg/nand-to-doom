/* n2fs internals. Not for embedders. Format: docs/contracts/FS.md. */
#ifndef N2FS_INT_H
#define N2FS_INT_H

#include "n2fs.h"
#include <n2d/abi.h>

#define BSIZE 4096u
#define BSHIFT 12
#define BMASK 4095u
#define SECS_PER_BLOCK 8u
#define BITS_PER_BLOCK 32768u
#define INODE_SIZE 128u
#define INODES_PER_BLOCK 32u
#define PTRS_PER_BLOCK 1024u
#define NDIRECT 14u
#define IND 14
#define DIND 15
#define INLINE_LINK 64u

#define MIN_BLOCKS 128u
#define MAX_BLOCKS (1u << 24)

#define MAGIC_JHDR 0x484A324Eu
#define MAGIC_JDESC 0x444A324Eu
#define MAGIC_DIR 0x4244324Eu
#define MAGIC_ORPHAN 0x524F324Eu
#define DESC_ENTRIES 508u
#define ORPHAN_SLOTS 1023u
#define CRC_TABLE 1024u            /* 4 x 256, for n2_crc */

#define DIR_HDR 16u
#define DIR_SLOT 12u
#define DIR_MAX_SLOTS 340u         /* (4096 - 16) / 12 */

/* Blocks written per atomic piece of a large write. */
#define WRITE_PIECE 16u
/* Worst case of distinct journaled blocks in one operation: every block bitmap
 * block plus a constant (the largest is a write piece, below 30). */
#define OP_CREDITS(bbm_blocks) ((bbm_blocks) + 64u)

/* ---- byte order ---- */
static inline uint32_t get16(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}
static inline uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static inline uint64_t get64(const uint8_t *p)
{
    return (uint64_t)get32(p) | (uint64_t)get32(p + 4) << 32;
}
static inline void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static inline void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
static inline void put64(uint8_t *p, uint64_t v)
{
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

/* ---- layout ---- */
struct geometry {
    uint32_t total;
    uint32_t j_start, j_blocks;
    uint32_t bbm_start, bbm_blocks;
    uint32_t ibm_start, ibm_blocks;
    uint32_t itab_start, itab_blocks;
    uint32_t inodes;
    uint32_t orphan;
    uint32_t data_start;           /* data area is [data_start, total - 1) */
    uint64_t fs_id;
    int64_t created;
};

/* ---- buffer cache ---- */
#define B_VALID 1u                 /* data is current and the buffer is hashed */
#define B_DATA 2u                  /* dirty file data, to be written in place */
#define B_TXN 4u                   /* modified by the running transaction: pinned */

struct buf {
    uint32_t blk;
    uint32_t flags;
    uint32_t refs;
    uint32_t txidx;
    struct buf *hnext;
    struct buf *prev, *next;       /* LRU list; only while refs == 0 and not B_TXN */
    uint8_t *data;
};

struct held {
    uint32_t ino, refs;
    struct held *next;
};
#define HELD_BUCKETS 64u

struct n2fs {
    struct n2fs_port port;
    struct geometry g;
    int ro;
    int no_jheader;                /* the journal header was damaged at mount */
    uint64_t first_seq;            /* start_seq as read or found at mount */
    int poisoned;

    /* cache */
    struct buf *bufs;
    uint32_t nbufs;
    struct buf **bhash;
    uint32_t bhash_mask;
    struct buf lru;                /* list head: next = most recent */
    uint32_t ndata;                /* buffers with B_DATA */
    int unflushed;                 /* something was written since the last flush */

    /* running transaction */
    struct buf **txn;
    uint32_t ntxn, txn_max;
    uint8_t *pending;              /* blocks freed by the running transaction */
    uint32_t pend_lo, pend_hi;     /* byte range of `pending` that may be non-zero */
    uint32_t npending;
    uint32_t nquarantined;         /* free blocks that still have an image in the log */

    /* log */
    uint32_t log_cap, log_head;    /* blocks */
    uint64_t next_seq;
    uint32_t log_txns;             /* committed transactions in the log */
    uint32_t *log_home;            /* per log block: home block, 0 if not an image */
    uint32_t *log_next;            /* hash chains over log blocks (index + 1) */
    uint32_t *log_hash;
    uint32_t log_hash_mask;

    /* allocation */
    uint32_t free_blocks, free_inodes;
    uint32_t rotor;                /* next block to try */
    uint32_t ino_hint;             /* no free inode below this one */
    uint32_t norphans;

    struct held *held[HELD_BUCKETS];
    uint8_t *scratch;              /* one block */
    uint8_t *descbuf;              /* one block */
    uint32_t crc_table[CRC_TABLE];
};

/* ---- in-memory inode ---- */
struct inode {
    uint32_t ino;
    uint32_t mode, nlink, uid, gid;
    uint64_t size;
    int64_t atime, mtime, ctime;
    uint32_t blocks, gen;
    uint32_t parent;               /* or rdev */
    uint32_t map[16];
};

static inline int is_dir(const struct inode *in)
{
    return (in->mode & N2D_S_IFMT) == N2D_S_IFDIR;
}
static inline int is_reg(const struct inode *in)
{
    return (in->mode & N2D_S_IFMT) == N2D_S_IFREG;
}
static inline int is_lnk(const struct inode *in)
{
    return (in->mode & N2D_S_IFMT) == N2D_S_IFLNK;
}

/* ---- cache.c: buffer cache, transactions, journal ---- */
void n2_crc_init(uint32_t *table);
uint32_t n2_crc(const uint32_t *table, const uint8_t *p, size_t n);
int n2_dev_read(struct n2fs *fs, uint32_t blk, uint8_t *data);
int n2_dev_write(struct n2fs *fs, uint32_t blk, const uint8_t *data);
int n2_dev_flush(struct n2fs *fs);
#define GET_READ 0                 /* read from disk if not cached */
#define GET_ZERO 1                 /* newly allocated: zero-filled */
#define GET_OVERWRITE 2            /* caller overwrites all of it */
int n2_get(struct n2fs *fs, uint32_t blk, int how, struct buf **out);
void n2_put(struct n2fs *fs, struct buf *b);
int n2_dirty_meta(struct n2fs *fs, struct buf *b);
int n2_dirty_data(struct n2fs *fs, struct buf *b);
int n2_forget(struct n2fs *fs, uint32_t blk);
int n2_in_use(struct n2fs *fs, uint32_t blk);
int n2_logged(struct n2fs *fs, uint32_t blk);
int n2_begin(struct n2fs *fs, uint32_t need_blocks);
int n2_fail(struct n2fs *fs);
int n2_commit(struct n2fs *fs);
int n2_checkpoint(struct n2fs *fs);
int n2_log_scan(struct n2fs *fs);
void n2_make_jheader(struct n2fs *fs, uint8_t *sector, uint64_t seq);

/* ---- inode.c: allocation, inodes, block mapping, file data ---- */
int n2_blk_ok(const struct n2fs *fs, uint32_t blk);
int n2_iget(struct n2fs *fs, uint32_t ino, struct inode *in);
void n2_idecode(const uint8_t *p, uint32_t ino, struct inode *in);
void n2_iencode(uint8_t *p, const struct inode *in);
int n2_iput(struct n2fs *fs, const struct inode *in);
int n2_ialloc(struct n2fs *fs, struct inode *in);
int n2_ifree(struct n2fs *fs, struct inode *in);
int n2_bmap(struct n2fs *fs, const struct inode *in, uint32_t lblk, uint32_t *pblk);
int n2_bmap_alloc(struct n2fs *fs, struct inode *in, uint32_t lblk, uint32_t *pblk, int *fresh);
int n2_need(struct n2fs *fs, const struct inode *in, uint32_t lblk, uint32_t n, uint32_t *need);
int n2_free_from(struct n2fs *fs, struct inode *in, uint32_t first);
int32_t n2_file_read(struct n2fs *fs, uint32_t ino, uint64_t off, uint8_t *buf, uint32_t count);
int32_t n2_file_write(struct n2fs *fs, uint32_t ino, uint64_t off, const uint8_t *buf, uint32_t count);
int n2_file_truncate(struct n2fs *fs, uint32_t ino, uint64_t size);
void n2_link_get(const struct inode *in, uint8_t *raw);
void n2_link_set(struct inode *in, const uint8_t *raw);

/* ---- dir.c ---- */
struct dirloc {
    uint32_t ino;                  /* 0: not found */
    uint32_t type;
    uint32_t lblk, slot;
    int fits;                      /* a block with room for the name exists */
    uint32_t fit_lblk;
};
uint32_t n2_name_hash(const uint8_t *name, uint32_t len);
int n2_dir_find(struct n2fs *fs, const struct inode *dir, const uint8_t *name, uint32_t len, struct dirloc *loc);
int n2_dir_need(struct n2fs *fs, const struct inode *dir, const struct dirloc *loc, uint32_t *need);
int n2_dir_insert(struct n2fs *fs, struct inode *dir, const uint8_t *name, uint32_t len,
                  uint32_t ino, uint32_t type, const struct dirloc *loc);
int n2_dir_remove(struct n2fs *fs, struct inode *dir, const struct dirloc *loc);
int n2_dir_replace(struct n2fs *fs, struct inode *dir, const struct dirloc *loc, uint32_t ino, uint32_t type);
int n2_dir_next(struct n2fs *fs, const struct inode *dir, uint32_t *cookie, struct n2fs_dirent *out);
int n2_dir_block(struct n2fs *fs, const struct inode *dir, uint32_t lblk, struct buf **out);

/* ---- super.c ---- */
int n2_parse_super(const uint32_t *crc_table, const uint8_t *sector, uint32_t sectors, struct geometry *g);
int n2_orphan_drop(struct n2fs *fs, uint32_t ino);

#endif
