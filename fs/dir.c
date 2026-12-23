/* n2fs: directories, as sequences of independent slotted pages (FS.md §1). */
#include "n2fs_int.h"

uint32_t n2_name_hash(const uint8_t *name, uint32_t len)
{
    uint32_t h = 2166136261u;
    while (len--)
        h = (h ^ *name++) * 16777619u;
    return h;
}

static uint8_t *slot_at(struct buf *b, uint32_t i)
{
    return b->data + DIR_HDR + i * DIR_SLOT;
}

static int page_ok(const uint8_t *p)
{
    uint32_t nslots = get16(p + 4), live = get16(p + 6), heap = get16(p + 8), bytes = get16(p + 10);
    return get32(p) == MAGIC_DIR && nslots <= DIR_MAX_SLOTS && live <= nslots && heap <= BSIZE &&
           heap >= DIR_HDR + nslots * DIR_SLOT && bytes <= BSIZE - heap;
}

/* Get a validated directory block. */
int n2_dir_block(struct n2fs *fs, const struct inode *dir, uint32_t lblk, struct buf **out)
{
    uint32_t p;
    int r = n2_bmap(fs, dir, lblk, &p);
    *out = 0;
    if (r)
        return r;
    if (!p)
        return -N2D_EIO;
    r = n2_get(fs, p, GET_READ, out);
    if (r)
        return r;
    if (!page_ok((*out)->data)) {
        n2_put(fs, *out);
        *out = 0;
        return -N2D_EIO;
    }
    return 0;
}

static uint32_t free_slot(struct buf *b)
{
    uint32_t i, n = get16(b->data + 4);
    if (get16(b->data + 6) == n)
        return n;
    for (i = 0; i < n; i++)
        if (get32(slot_at(b, i)) == 0)
            return i;
    return n;
}

static int page_fits(struct buf *b, uint32_t len)
{
    uint32_t n = get16(b->data + 4), used = get16(b->data + 10);
    if (DIR_HDR + n * DIR_SLOT + used + len > BSIZE)
        return 0;
    if (free_slot(b) < n)
        return 1;
    return n < DIR_MAX_SLOTS && DIR_HDR + (n + 1) * DIR_SLOT + used + len <= BSIZE;
}

/* Look a name up; also find where it could be inserted. */
int n2_dir_find(struct n2fs *fs, const struct inode *dir, const uint8_t *name, uint32_t len, struct dirloc *loc)
{
    uint32_t nblk = (uint32_t)(dir->size >> BSHIFT), l, i, n, off, hash = n2_name_hash(name, len);
    struct buf *b;
    const uint8_t *s;
    int r;

    memset(loc, 0, sizeof *loc);
    for (l = 0; l < nblk; l++) {
        r = n2_dir_block(fs, dir, l, &b);
        if (r)
            return r;
        n = get16(b->data + 4);
        for (i = 0; i < n; i++) {
            s = slot_at(b, i);
            if (get32(s + 4) != hash || s[10] != len || get32(s) == 0)
                continue;
            off = get16(s + 8);
            if (off + len > BSIZE) {
                n2_put(fs, b);
                return -N2D_EIO;
            }
            if (memcmp(b->data + off, name, len) == 0) {
                loc->ino = get32(s);
                loc->type = s[11];
                loc->lblk = l;
                loc->slot = i;
                n2_put(fs, b);
                return 0;
            }
        }
        if (!loc->fits && page_fits(b, len)) {
            loc->fits = 1;
            loc->fit_lblk = l;
        }
        n2_put(fs, b);
    }
    return 0;
}

int n2_dir_need(struct n2fs *fs, const struct inode *dir, const struct dirloc *loc, uint32_t *need)
{
    *need = 0;
    if (loc->fits)
        return 0;
    if (dir->size >= N2FS_MAX_SIZE)
        return -N2D_ENOSPC;
    return n2_need(fs, dir, (uint32_t)(dir->size >> BSHIFT), 1, need);
}

/* Move all live names to the end of the page. Slots stay where they are. */
static int compact(struct n2fs *fs, struct buf *b)
{
    uint32_t n = get16(b->data + 4), i, off, len, top = BSIZE, floor = DIR_HDR + n * DIR_SLOT;
    uint8_t *s, *old = fs->scratch;

    memcpy(old, b->data, BSIZE);
    for (i = 0; i < n; i++) {
        s = slot_at(b, i);
        if (get32(s) == 0)
            continue;
        off = get16(s + 8);
        len = s[10];
        if (off + len > BSIZE || top - floor < len)
            return -N2D_EIO;
        top -= len;
        memcpy(b->data + top, old + off, len);
        put16(s + 8, top);
    }
    put16(b->data + 8, top);
    return 0;
}

/* Insert after n2_dir_find (loc) said where. The caller stores the inode. */
int n2_dir_insert(struct n2fs *fs, struct inode *dir, const uint8_t *name, uint32_t len,
                  uint32_t ino, uint32_t type, const struct dirloc *loc)
{
    struct buf *b;
    uint32_t p, slot, n, heap;
    uint8_t *s;
    int r, fresh;

    if (loc->fits) {
        r = n2_dir_block(fs, dir, loc->fit_lblk, &b);
        if (r)
            return r;
    } else {
        r = n2_bmap_alloc(fs, dir, (uint32_t)(dir->size >> BSHIFT), &p, &fresh);
        if (r)
            return r;
        if (!fresh)
            return -N2D_EIO;       /* mapped beyond the end */
        r = n2_get(fs, p, GET_ZERO, &b);
        if (r)
            return r;
        put32(b->data, MAGIC_DIR);
        put16(b->data + 8, BSIZE);
        dir->size += BSIZE;
    }
    r = -N2D_EIO;
    if (!page_fits(b, len))
        goto out;
    slot = free_slot(b);
    n = get16(b->data + 4);
    if (DIR_HDR + (slot == n ? n + 1 : n) * DIR_SLOT + len > get16(b->data + 8) && compact(fs, b))
        goto out;
    heap = get16(b->data + 8);
    if (DIR_HDR + (slot == n ? n + 1 : n) * DIR_SLOT + len > heap)
        goto out;
    if (slot == n)
        put16(b->data + 4, n + 1);
    heap -= len;
    memcpy(b->data + heap, name, len);
    put16(b->data + 8, heap);
    put16(b->data + 6, get16(b->data + 6) + 1);
    put16(b->data + 10, get16(b->data + 10) + len);
    s = slot_at(b, slot);
    put32(s, ino);
    put32(s + 4, n2_name_hash(name, len));
    put16(s + 8, heap);
    s[10] = (uint8_t)len;
    s[11] = (uint8_t)type;
    r = n2_dirty_meta(fs, b);
out:
    n2_put(fs, b);
    return r;
}

int n2_dir_replace(struct n2fs *fs, struct inode *dir, const struct dirloc *loc, uint32_t ino, uint32_t type)
{
    struct buf *b;
    int r = n2_dir_block(fs, dir, loc->lblk, &b);
    if (r)
        return r;
    put32(slot_at(b, loc->slot), ino);
    slot_at(b, loc->slot)[11] = (uint8_t)type;
    r = n2_dirty_meta(fs, b);
    n2_put(fs, b);
    return r;
}

/* Remove the entry at loc and give back empty blocks at the end. */
int n2_dir_remove(struct n2fs *fs, struct inode *dir, const struct dirloc *loc)
{
    struct buf *b;
    uint8_t *s;
    uint32_t live, len, last;
    int r = n2_dir_block(fs, dir, loc->lblk, &b);
    if (r)
        return r;
    s = slot_at(b, loc->slot);
    live = get16(b->data + 6);
    len = s[10];
    if (get32(s) == 0 || live == 0 || get16(b->data + 10) < len) {
        n2_put(fs, b);
        return -N2D_EIO;
    }
    memset(s, 0, DIR_SLOT);
    put16(b->data + 6, live - 1);
    put16(b->data + 10, get16(b->data + 10) - len);
    if (live == 1) {
        put16(b->data + 4, 0);
        put16(b->data + 8, BSIZE);
    }
    r = n2_dirty_meta(fs, b);
    n2_put(fs, b);
    if (r || live > 1 || loc->lblk + 1 != dir->size >> BSHIFT)
        return r;
    last = loc->lblk;
    while (last > 0) {
        r = n2_dir_block(fs, dir, last - 1, &b);
        if (r)
            return r;
        live = get16(b->data + 6);
        n2_put(fs, b);
        if (live)
            break;
        last--;
    }
    dir->size = (uint64_t)last << BSHIFT;
    return n2_free_from(fs, dir, last);
}

int n2_dir_next(struct n2fs *fs, const struct inode *dir, uint32_t *cookie, struct n2fs_dirent *out)
{
    uint32_t c = *cookie, nblk = (uint32_t)(dir->size >> BSHIFT), l, i, n, off, len;
    struct buf *b;
    const uint8_t *s;
    int r;

    if (dir->nlink == 0)
        return 0;                  /* removed, but still open */
    if (c < 2) {
        out->ino = c ? dir->parent : dir->ino;
        out->type = N2D_S_IFDIR >> 12;
        out->namelen = (uint8_t)(c + 1);
        memcpy(out->name, "..", 3);
        out->name[c + 1] = 0;
        *cookie = c + 1;
        return 1;
    }
    l = (c - 2) >> 9;
    i = (c - 2) & 511;
    for (; l < nblk; l++, i = 0) {
        r = n2_dir_block(fs, dir, l, &b);
        if (r)
            return r;
        n = get16(b->data + 4);
        for (; i < n; i++) {
            s = slot_at(b, i);
            if (get32(s) == 0)
                continue;
            off = get16(s + 8);
            len = s[10];
            if (off + len > BSIZE || len == 0) {
                n2_put(fs, b);
                return -N2D_EIO;
            }
            out->ino = get32(s);
            out->type = s[11];
            out->namelen = (uint8_t)len;
            memcpy(out->name, b->data + off, len);
            out->name[len] = 0;
            n2_put(fs, b);
            for (off = 0; off < len; off++)     /* "../x" would lead programs elsewhere */
                if (out->name[off] == 0 || out->name[off] == '/')
                    return -N2D_EIO;
            *cookie = (l << 9) + i + 3;
            return 1;
        }
        n2_put(fs, b);
    }
    return 0;
}
