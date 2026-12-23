/* n2fs: block and inode allocation, block mapping, file data. */
#include "n2fs_int.h"

int n2_blk_ok(const struct n2fs *fs, uint32_t blk)
{
    return blk >= fs->g.data_start && blk < fs->g.total - 1;
}

/* ---- block bitmap ---- */

static int is_pending(const struct n2fs *fs, uint32_t blk)
{
    return fs->pending[blk >> 3] >> (blk & 7) & 1;
}

/* Next-fit. n2_begin has made sure that a usable block exists. */
static int balloc(struct n2fs *fs, uint32_t *out)
{
    uint32_t blk = fs->rotor, end = fs->g.total - 1, left = end - fs->g.data_start, step;
    uint32_t cur = 0xFFFFFFFFu, bb;
    struct buf *b = 0;
    int r;

    if (!n2_blk_ok(fs, blk))
        blk = fs->g.data_start;
    while (left) {
        bb = blk / BITS_PER_BLOCK;
        if (bb != cur) {
            n2_put(fs, b);
            r = n2_get(fs, fs->g.bbm_start + bb, GET_READ, &b);
            if (r)
                return r;
            cur = bb;
        }
        step = 1;
        if ((blk & 7) == 0 && b->data[(blk % BITS_PER_BLOCK) >> 3] == 0xFF) {
            step = end - blk < 8 ? end - blk : 8;
        } else if (!(b->data[(blk % BITS_PER_BLOCK) >> 3] >> (blk & 7) & 1) && !is_pending(fs, blk) &&
                   !n2_logged(fs, blk)) {
            if (n2_in_use(fs, blk)) {
                n2_put(fs, b);
                return -N2D_EIO;   /* bitmap and block pointers disagree */
            }
            b->data[(blk % BITS_PER_BLOCK) >> 3] |= (uint8_t)(1u << (blk & 7));
            r = n2_dirty_meta(fs, b);
            n2_put(fs, b);
            if (r)
                return r;
            fs->free_blocks--;
            fs->rotor = blk + 1;
            *out = blk;
            return 0;
        }
        left = left > step ? left - step : 0;
        blk += step;
        if (blk >= end)
            blk = fs->g.data_start;
    }
    n2_put(fs, b);
    return -N2D_ENOSPC;
}

static int bfree(struct n2fs *fs, uint32_t blk)
{
    struct buf *b;
    uint32_t i = blk >> 3;
    uint8_t *p, bit = (uint8_t)(1u << (blk & 7));
    int r;

    if (!n2_blk_ok(fs, blk))
        return -N2D_EIO;
    r = n2_get(fs, fs->g.bbm_start + blk / BITS_PER_BLOCK, GET_READ, &b);
    if (r)
        return r;
    p = &b->data[(blk % BITS_PER_BLOCK) >> 3];
    if (!(*p & bit)) {
        n2_put(fs, b);
        return -N2D_EIO;           /* freed twice */
    }
    *p &= (uint8_t)~bit;
    r = n2_dirty_meta(fs, b);
    n2_put(fs, b);
    if (r)
        return r;
    fs->free_blocks++;
    fs->pending[i] |= bit;
    fs->npending++;
    if (i < fs->pend_lo)
        fs->pend_lo = i;
    if (i > fs->pend_hi)
        fs->pend_hi = i;
    return n2_forget(fs, blk);
}

/* ---- inodes ---- */

void n2_idecode(const uint8_t *p, uint32_t ino, struct inode *in)
{
    uint32_t i;
    in->ino = ino;
    in->mode = get32(p);
    in->nlink = get32(p + 4);
    in->uid = get32(p + 8);
    in->gid = get32(p + 12);
    in->size = get64(p + 16);
    in->atime = (int64_t)get64(p + 24);
    in->mtime = (int64_t)get64(p + 32);
    in->ctime = (int64_t)get64(p + 40);
    in->blocks = get32(p + 48);
    in->gen = get32(p + 52);
    in->parent = get32(p + 56);
    for (i = 0; i < 16; i++)
        in->map[i] = get32(p + 64 + 4 * i);
}

void n2_iencode(uint8_t *p, const struct inode *in)
{
    uint32_t i;
    put32(p, in->mode);
    put32(p + 4, in->nlink);
    put32(p + 8, in->uid);
    put32(p + 12, in->gid);
    put64(p + 16, in->size);
    put64(p + 24, (uint64_t)in->atime);
    put64(p + 32, (uint64_t)in->mtime);
    put64(p + 40, (uint64_t)in->ctime);
    put32(p + 48, in->blocks);
    put32(p + 52, in->gen);
    put32(p + 56, in->parent);
    put32(p + 60, 0);
    for (i = 0; i < 16; i++)
        put32(p + 64 + 4 * i, in->map[i]);
}

/* Inline symlink targets live in the map area. */
void n2_link_get(const struct inode *in, uint8_t *raw)
{
    uint32_t i;
    for (i = 0; i < 16; i++)
        put32(raw + 4 * i, in->map[i]);
}

void n2_link_set(struct inode *in, const uint8_t *raw)
{
    uint32_t i;
    for (i = 0; i < 16; i++)
        in->map[i] = get32(raw + 4 * i);
}

static int inode_buf(struct n2fs *fs, uint32_t ino, struct buf **b, uint8_t **p)
{
    int r;
    if (ino == 0 || ino >= fs->g.inodes)
        return -N2D_ENOENT;
    r = n2_get(fs, fs->g.itab_start + ino / INODES_PER_BLOCK, GET_READ, b);
    if (r)
        return r;
    *p = (*b)->data + (ino % INODES_PER_BLOCK) * INODE_SIZE;
    return 0;
}

int n2_iget(struct n2fs *fs, uint32_t ino, struct inode *in)
{
    struct buf *b;
    uint8_t *p;
    int r = inode_buf(fs, ino, &b, &p);
    if (r)
        return r;
    n2_idecode(p, ino, in);
    n2_put(fs, b);
    if (in->mode == 0)
        return -N2D_ENOENT;        /* not allocated */
    if (in->size > N2FS_MAX_SIZE || (is_dir(in) && (in->size & BMASK)) ||
        (is_lnk(in) && (in->size == 0 || in->size > N2FS_SYMLINK_MAX)))
        return -N2D_EIO;
    return 0;
}

int n2_iput(struct n2fs *fs, const struct inode *in)
{
    struct buf *b;
    uint8_t *p;
    int r = inode_buf(fs, in->ino, &b, &p);
    if (r)
        return r;
    n2_iencode(p, in);
    r = n2_dirty_meta(fs, b);
    n2_put(fs, b);
    return r;
}

/* Lowest free inode. Everything but ino and gen is zero on return. */
int n2_ialloc(struct n2fs *fs, struct inode *in)
{
    uint32_t ino = fs->ino_hint, bit;
    struct buf *b = 0, *tb;
    uint8_t *p;
    int r;

    while (ino < fs->g.inodes) {
        bit = ino % BITS_PER_BLOCK;
        if (!b) {
            r = n2_get(fs, fs->g.ibm_start + ino / BITS_PER_BLOCK, GET_READ, &b);
            if (r)
                return r;
        }
        if (!(b->data[bit >> 3] >> (bit & 7) & 1)) {
            r = inode_buf(fs, ino, &tb, &p);
            if (!r) {
                memset(in, 0, sizeof *in);
                in->ino = ino;
                in->gen = get32(p + 52) + 1;
                if (get32(p) != 0)
                    r = -N2D_EIO;      /* the bitmap is wrong: it is in use */
                n2_put(fs, tb);
            }
            if (!r) {
                b->data[bit >> 3] |= (uint8_t)(1u << (bit & 7));
                r = n2_dirty_meta(fs, b);
            }
            n2_put(fs, b);
            if (r)
                return r;
            fs->free_inodes--;
            fs->ino_hint = ino + 1;
            return 0;
        }
        ino++;
        if (ino % BITS_PER_BLOCK == 0) {
            n2_put(fs, b);
            b = 0;
        }
    }
    n2_put(fs, b);
    return -N2D_ENOSPC;
}

/* Free the inode and everything it maps. */
int n2_ifree(struct n2fs *fs, struct inode *in)
{
    struct buf *b;
    struct inode zero;
    uint32_t bit = in->ino % BITS_PER_BLOCK;
    uint8_t mask = (uint8_t)(1u << (bit & 7));
    int r;

    if (is_lnk(in) && in->blocks == 0)
        memset(in->map, 0, sizeof in->map);
    if (is_dir(in) || is_reg(in) || is_lnk(in)) {
        r = n2_free_from(fs, in, 0);
        if (r)
            return r;
    }
    if (in->blocks != 0)
        return -N2D_EIO;
    memset(&zero, 0, sizeof zero);
    zero.ino = in->ino;
    zero.gen = in->gen;
    r = n2_iput(fs, &zero);
    if (r)
        return r;
    r = n2_get(fs, fs->g.ibm_start + in->ino / BITS_PER_BLOCK, GET_READ, &b);
    if (r)
        return r;
    if (!(b->data[bit >> 3] & mask)) {
        n2_put(fs, b);
        return -N2D_EIO;
    }
    b->data[bit >> 3] &= (uint8_t)~mask;
    r = n2_dirty_meta(fs, b);
    n2_put(fs, b);
    fs->free_inodes++;
    if (in->ino < fs->ino_hint)
        fs->ino_hint = in->ino;
    return r;
}

/* ---- block mapping ---- */

/* Read one entry of an indirect block. */
static int read_ptr(struct n2fs *fs, uint32_t blk, uint32_t idx, uint32_t *out)
{
    struct buf *b;
    int r;
    if (!n2_blk_ok(fs, blk))
        return -N2D_EIO;
    r = n2_get(fs, blk, GET_READ, &b);
    if (r)
        return r;
    *out = get32(b->data + 4 * idx);
    n2_put(fs, b);
    return 0;
}

/* *pblk = 0 for a hole. */
int n2_bmap(struct n2fs *fs, const struct inode *in, uint32_t lblk, uint32_t *pblk)
{
    uint32_t p;
    int r;

    *pblk = 0;
    if (lblk < NDIRECT) {
        p = in->map[lblk];
    } else if (lblk - NDIRECT < PTRS_PER_BLOCK) {
        if (!in->map[IND])
            return 0;
        r = read_ptr(fs, in->map[IND], lblk - NDIRECT, &p);
        if (r)
            return r;
    } else {
        lblk -= NDIRECT + PTRS_PER_BLOCK;
        if (lblk >= PTRS_PER_BLOCK * PTRS_PER_BLOCK)
            return -N2D_EFBIG;
        if (!in->map[DIND])
            return 0;
        r = read_ptr(fs, in->map[DIND], lblk / PTRS_PER_BLOCK, &p);
        if (r || !p)
            return r;
        r = read_ptr(fs, p, lblk % PTRS_PER_BLOCK, &p);
        if (r)
            return r;
    }
    if (p && !n2_blk_ok(fs, p))
        return -N2D_EIO;
    *pblk = p;
    return 0;
}

/* Blocks that must be allocated to map [lblk, lblk + n) completely. */
int n2_need(struct n2fs *fs, const struct inode *in, uint32_t lblk, uint32_t n, uint32_t *need)
{
    uint32_t c = 0, i, l, p, last_l1 = 0xFFFFFFFFu;
    int ind_counted = 0, dind_counted = 0, r;

    for (i = lblk; i < lblk + n; i++) {
        r = n2_bmap(fs, in, i, &p);
        if (r)
            return r;
        if (p)
            continue;
        c++;
        if (i < NDIRECT)
            continue;
        if (i - NDIRECT < PTRS_PER_BLOCK) {
            if (!in->map[IND] && !ind_counted) {
                c++;
                ind_counted = 1;
            }
            continue;
        }
        l = (i - NDIRECT - PTRS_PER_BLOCK) / PTRS_PER_BLOCK;
        if (!in->map[DIND]) {
            if (!dind_counted) {
                c++;
                dind_counted = 1;
            }
            p = 0;
        } else {
            r = read_ptr(fs, in->map[DIND], l, &p);
            if (r)
                return r;
        }
        if (!p && l != last_l1) {
            c++;
            last_l1 = l;
        }
    }
    *need = c;
    return 0;
}

/* Allocate a zeroed indirect block. */
static int new_indirect(struct n2fs *fs, struct inode *in, uint32_t *blk)
{
    struct buf *b;
    int r = balloc(fs, blk);
    if (r)
        return r;
    r = n2_get(fs, *blk, GET_ZERO, &b);
    if (r)
        return r;
    r = n2_dirty_meta(fs, b);
    n2_put(fs, b);
    in->blocks++;
    return r;
}

/* Entry idx of indirect block blk, allocating what it points to if empty:
 * an indirect block if `level`, otherwise a data block. */
static int ptr_alloc(struct n2fs *fs, struct inode *in, uint32_t blk, uint32_t idx, int level,
                     uint32_t *out, int *fresh)
{
    struct buf *b;
    int r;

    if (!n2_blk_ok(fs, blk))
        return -N2D_EIO;
    r = n2_get(fs, blk, GET_READ, &b);
    if (r)
        return r;
    *out = get32(b->data + 4 * idx);
    if (*out == 0) {
        if (level) {
            r = new_indirect(fs, in, out);
        } else {
            r = balloc(fs, out);
            in->blocks++;
            *fresh = 1;
        }
        if (!r) {
            put32(b->data + 4 * idx, *out);
            r = n2_dirty_meta(fs, b);
        }
    }
    n2_put(fs, b);
    return r;
}

/* Map lblk, allocating if needed (*fresh = 1: the block has no content yet).
 * The caller stores the inode. */
int n2_bmap_alloc(struct n2fs *fs, struct inode *in, uint32_t lblk, uint32_t *pblk, int *fresh)
{
    uint32_t l1;
    int r = 0;

    *fresh = 0;
    if (lblk < NDIRECT) {
        if (!in->map[lblk]) {
            r = balloc(fs, &in->map[lblk]);
            in->blocks++;
            *fresh = 1;
        }
        *pblk = in->map[lblk];
    } else if (lblk - NDIRECT < PTRS_PER_BLOCK) {
        if (!in->map[IND])
            r = new_indirect(fs, in, &in->map[IND]);
        if (!r)
            r = ptr_alloc(fs, in, in->map[IND], lblk - NDIRECT, 0, pblk, fresh);
    } else {
        lblk -= NDIRECT + PTRS_PER_BLOCK;
        if (lblk >= PTRS_PER_BLOCK * PTRS_PER_BLOCK)
            return -N2D_EFBIG;
        if (!in->map[DIND])
            r = new_indirect(fs, in, &in->map[DIND]);
        if (!r)
            r = ptr_alloc(fs, in, in->map[DIND], lblk / PTRS_PER_BLOCK, 1, &l1, fresh);
        if (!r)
            r = ptr_alloc(fs, in, l1, lblk % PTRS_PER_BLOCK, 0, pblk, fresh);
    }
    if (!r && !n2_blk_ok(fs, *pblk))
        r = -N2D_EIO;
    return r;
}

/* Free entries [first, 1024) of the indirect block *ref; `level` 1 means that
 * they are indirect blocks themselves. If none is left, free the block too and
 * clear *ref. `first` counts file blocks below this indirect block. */
static int free_indirect(struct n2fs *fs, struct inode *in, uint32_t *ref, uint32_t first, int level)
{
    struct buf *b;
    uint32_t blk = *ref, i, p, old, from, sub;
    int r, changed = 0, keep = 0;

    if (!blk)
        return 0;
    if (!n2_blk_ok(fs, blk))
        return -N2D_EIO;
    r = n2_get(fs, blk, GET_READ, &b);
    if (r)
        return r;
    from = level ? first / PTRS_PER_BLOCK : first;
    for (i = 0; i < from && !keep; i++)
        if (get32(b->data + 4 * i))
            keep = 1;
    for (i = from; i < PTRS_PER_BLOCK; i++) {
        p = old = get32(b->data + 4 * i);
        if (!p)
            continue;
        if (level) {
            sub = i == from ? first % PTRS_PER_BLOCK : 0;
            r = free_indirect(fs, in, &p, sub, 0);
        } else {
            r = bfree(fs, p);
            in->blocks--;
            p = 0;
        }
        if (r) {
            n2_put(fs, b);
            return r;
        }
        if (p)
            keep = 1;
        if (p != old) {
            put32(b->data + 4 * i, p);
            changed = 1;
        }
    }
    r = keep && changed ? n2_dirty_meta(fs, b) : 0;
    n2_put(fs, b);
    if (!r && !keep) {
        r = bfree(fs, blk);
        in->blocks--;
        *ref = 0;
    }
    return r;
}

/* Free every block at or after file block `first`. The caller stores the inode. */
int n2_free_from(struct n2fs *fs, struct inode *in, uint32_t first)
{
    uint32_t i;
    int r;

    for (i = first; i < NDIRECT; i++) {
        if (!in->map[i])
            continue;
        r = bfree(fs, in->map[i]);
        if (r)
            return r;
        in->map[i] = 0;
        in->blocks--;
    }
    first = first > NDIRECT ? first - NDIRECT : 0;
    if (first < PTRS_PER_BLOCK) {
        r = free_indirect(fs, in, &in->map[IND], first, 0);
        if (r)
            return r;
    }
    first = first > PTRS_PER_BLOCK ? first - PTRS_PER_BLOCK : 0;
    return free_indirect(fs, in, &in->map[DIND], first, 1);
}

/* ---- file data ---- */

int32_t n2_file_read(struct n2fs *fs, uint32_t ino, uint64_t off, uint8_t *buf, uint32_t count)
{
    struct inode in;
    struct buf *b;
    uint32_t done = 0, n, o, p;
    int r = n2_iget(fs, ino, &in);

    if (r)
        return r;
    if (is_dir(&in))
        return -N2D_EISDIR;
    if (!is_reg(&in))
        return -N2D_EINVAL;
    if (off >= in.size)
        return 0;
    if (count > in.size - off)
        count = (uint32_t)(in.size - off);
    if (count > 1u << 30)
        count = 1u << 30;
    while (done < count) {
        o = (uint32_t)off & BMASK;
        n = BSIZE - o;
        if (n > count - done)
            n = count - done;
        r = n2_bmap(fs, &in, (uint32_t)(off >> BSHIFT), &p);
        if (!r && p) {
            r = n2_get(fs, p, GET_READ, &b);
            if (!r) {
                memcpy(buf + done, b->data + o, n);
                n2_put(fs, b);
            }
        } else if (!r) {
            memset(buf + done, 0, n);
        }
        if (r)
            return done ? (int32_t)done : r;
        done += n;
        off += n;
    }
    return (int32_t)done;
}

/* Zero what lies beyond the end of the file in its last block. When the file
 * is being extended it is plain data; when it is being shortened it must be
 * atomic with the new size, so it goes through the journal. */
static int zero_tail(struct n2fs *fs, struct inode *in, uint64_t size, int journaled)
{
    uint32_t o = (uint32_t)size & BMASK, p;
    struct buf *b;
    int r;

    if (!o)
        return 0;
    r = n2_bmap(fs, in, (uint32_t)(size >> BSHIFT), &p);
    if (r || !p)
        return r;
    r = n2_get(fs, p, GET_READ, &b);
    if (r)
        return r;
    memset(b->data + o, 0, BSIZE - o);
    r = journaled ? n2_dirty_meta(fs, b) : n2_dirty_data(fs, b);
    n2_put(fs, b);
    return r;
}

/* Write [off, off + count) within at most WRITE_PIECE blocks, as part of the
 * running transaction. */
static int write_piece(struct n2fs *fs, struct inode *in, uint64_t off, const uint8_t *buf, uint32_t count)
{
    struct buf *b;
    uint32_t n, o, p;
    int r, fresh;

    if (off > in->size) {
        r = zero_tail(fs, in, in->size, 0);
        if (r)
            return r;
    }
    while (count) {
        o = (uint32_t)off & BMASK;
        n = BSIZE - o;
        if (n > count)
            n = count;
        r = n2_bmap_alloc(fs, in, (uint32_t)(off >> BSHIFT), &p, &fresh);
        if (r)
            return r;
        r = n2_get(fs, p, n == BSIZE ? GET_OVERWRITE : fresh ? GET_ZERO : GET_READ, &b);
        if (r)
            return r;
        memcpy(b->data + o, buf, n);
        r = n2_dirty_data(fs, b);
        n2_put(fs, b);
        if (r)
            return r;
        buf += n;
        off += n;
        count -= n;
    }
    if (off > in->size)
        in->size = off;
    in->mtime = in->ctime = fs->port.now(fs->port.ctx);
    return n2_iput(fs, in);
}

int32_t n2_file_write(struct n2fs *fs, uint32_t ino, uint64_t off, const uint8_t *buf, uint32_t count)
{
    struct inode in;
    uint32_t done = 0, n, need, first, blocks;
    int r = n2_iget(fs, ino, &in);

    if (fs->ro)
        return -N2D_EROFS;
    if (r)
        return r;
    if (is_dir(&in))
        return -N2D_EISDIR;
    if (!is_reg(&in))
        return -N2D_EINVAL;
    if (count == 0)
        return 0;
    if (off >= N2FS_MAX_SIZE)
        return -N2D_EFBIG;
    if (count > N2FS_MAX_SIZE - off)
        count = (uint32_t)(N2FS_MAX_SIZE - off);
    if (count > 1u << 30)
        count = 1u << 30;
    while (done < count) {
        first = (uint32_t)(off >> BSHIFT);
        n = WRITE_PIECE * BSIZE - ((uint32_t)off & BMASK);
        if (n > count - done)
            n = count - done;
        blocks = (((uint32_t)off & BMASK) + n + BMASK) >> BSHIFT;
        r = n2_need(fs, &in, first, blocks, &need);
        if (!r && need > fs->free_blocks) {
            /* Nearly full: go block by block. */
            if (n > BSIZE - ((uint32_t)off & BMASK))
                n = BSIZE - ((uint32_t)off & BMASK);
            r = n2_need(fs, &in, first, 1, &need);
        }
        if (!r)
            r = n2_begin(fs, need);
        if (!r && write_piece(fs, &in, off, buf + done, n))
            r = n2_fail(fs);
        if (r)
            return done && r == -N2D_ENOSPC ? (int32_t)done : r;
        done += n;
        off += n;
    }
    return (int32_t)done;
}

int n2_file_truncate(struct n2fs *fs, uint32_t ino, uint64_t size)
{
    struct inode in;
    int r = n2_iget(fs, ino, &in);

    if (r)
        return r;
    if (is_dir(&in))
        return -N2D_EISDIR;
    if (!is_reg(&in))
        return -N2D_EINVAL;
    if (size > N2FS_MAX_SIZE)
        return -N2D_EFBIG;
    r = n2_begin(fs, 0);
    if (r)
        return r;
    if (size > in.size) {
        r = zero_tail(fs, &in, in.size, 0);
    } else if (size < in.size) {
        r = zero_tail(fs, &in, size, 1);
        if (!r)
            r = n2_free_from(fs, &in, (uint32_t)((size + BMASK) >> BSHIFT));
    }
    in.size = size;
    in.mtime = in.ctime = fs->port.now(fs->port.ctx);
    if (!r)
        r = n2_iput(fs, &in);
    return r ? n2_fail(fs) : 0;
}
