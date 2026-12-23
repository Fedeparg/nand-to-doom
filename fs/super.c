/* n2fs: superblock, format, mount, unmount. */
#include "n2fs_int.h"

static const uint8_t super_magic[8] = { 'N', '2', 'F', 'S', 'v', '1', 0, 0 };

static uint32_t ceil_div(uint32_t a, uint32_t b)
{
    return a / b + (a % b != 0);
}

static uint32_t min_journal(uint32_t bbm_blocks)
{
    /* header + descriptors + one maximal operation */
    return 1 + 2 + OP_CREDITS(bbm_blocks);
}

/* The whole layout follows from three numbers. 0 if it is impossible. */
static int make_layout(struct geometry *g, uint32_t total, uint32_t journal, uint32_t itab)
{
    if (total < MIN_BLOCKS || total > MAX_BLOCKS || journal > total || itab == 0 || itab > total)
        return 0;
    g->total = total;
    g->j_start = 1;
    g->j_blocks = journal;
    g->bbm_start = 1 + journal;
    g->bbm_blocks = ceil_div(total, BITS_PER_BLOCK);
    g->ibm_start = g->bbm_start + g->bbm_blocks;
    g->ibm_blocks = ceil_div(itab, BITS_PER_BLOCK / INODES_PER_BLOCK);
    g->itab_start = g->ibm_start + g->ibm_blocks;
    g->itab_blocks = itab;
    g->inodes = itab * INODES_PER_BLOCK;
    g->orphan = g->itab_start + itab;
    g->data_start = g->orphan + 1;
    return journal >= min_journal(g->bbm_blocks) && g->data_start + 8 < total - 1;
}

static void encode_super(const uint32_t *crc_table, const struct geometry *g, uint8_t *s)
{
    memset(s, 0, N2FS_SECTOR_SIZE);
    memcpy(s, super_magic, 8);
    put32(s + 8, BSIZE);
    put32(s + 12, g->total);
    put32(s + 16, g->j_start);
    put32(s + 20, g->j_blocks);
    put32(s + 24, g->bbm_start);
    put32(s + 28, g->bbm_blocks);
    put32(s + 32, g->ibm_start);
    put32(s + 36, g->ibm_blocks);
    put32(s + 40, g->itab_start);
    put32(s + 44, g->itab_blocks);
    put32(s + 48, g->inodes);
    put32(s + 52, g->orphan);
    put32(s + 56, g->data_start);
    put64(s + 60, g->fs_id);
    put64(s + 68, (uint64_t)g->created);
    put32(s + 508, n2_crc(crc_table, s, 508));
}

/* Decode and validate; the layout must be the one we would compute. */
int n2_parse_super(const uint32_t *crc_table, const uint8_t *s, uint32_t sectors, struct geometry *g)
{
    uint8_t again[N2FS_SECTOR_SIZE];

    if (memcmp(s, super_magic, 8) != 0 || get32(s + 508) != n2_crc(crc_table, s, 508))
        return -N2D_EINVAL;
    if (get32(s + 12) > sectors / SECS_PER_BLOCK)
        return -N2D_EINVAL;
    memset(g, 0, sizeof *g);
    if (!make_layout(g, get32(s + 12), get32(s + 20), get32(s + 44)))
        return -N2D_EINVAL;
    g->fs_id = get64(s + 60);
    g->created = (int64_t)get64(s + 68);
    encode_super(crc_table, g, again);
    return memcmp(s, again, N2FS_SECTOR_SIZE) == 0 ? 0 : -N2D_EINVAL;
}

/* ---- format ---- */

static int fmt_write(const struct n2fs_port *port, uint32_t blk, const uint8_t *data)
{
    return port->write(port->ctx, blk * SECS_PER_BLOCK, SECS_PER_BLOCK, data) ? -N2D_EIO : 0;
}

/* Bitmap area with bits [0, low) and [high, end of area) set. */
static int fmt_bitmap(const struct n2fs_port *port, uint8_t *blk, uint32_t start, uint32_t nblk,
                      uint32_t low, uint32_t high)
{
    uint32_t b, i, first;
    int r;
    for (b = 0; b < nblk; b++) {
        memset(blk, 0, BSIZE);
        first = b * BITS_PER_BLOCK;
        for (i = 0; i < BITS_PER_BLOCK; i++)
            if (first + i < low || first + i >= high)
                blk[i >> 3] |= (uint8_t)(1u << (i & 7));
        r = fmt_write(port, start + b, blk);
        if (r)
            return r;
    }
    return 0;
}

static int do_format(const struct n2fs_port *port, struct n2fs *fs, uint8_t *blk, const struct n2fs_format_opts *o)
{
    struct geometry *g = &fs->g;
    struct inode root;
    uint32_t total = port->sectors / SECS_PER_BLOCK, itab, journal, jmin, b;
    int r;

    if (total > MAX_BLOCKS)
        total = MAX_BLOCKS;
    if (total < MIN_BLOCKS)
        return -N2D_EINVAL;
    if (o->inodes > total * 4)
        return -N2D_EINVAL;
    itab = ceil_div(o->inodes ? o->inodes : total / 4, INODES_PER_BLOCK);
    jmin = min_journal(ceil_div(total, BITS_PER_BLOCK));
    journal = o->journal_blocks;
    if (!journal) {
        journal = total / 16;
        if (journal > 2048)
            journal = 2048;
    }
    if (journal < jmin) {
        if (o->journal_blocks)
            return -N2D_EINVAL;
        journal = jmin;
    }
    if (!make_layout(g, total, journal, itab))
        return -N2D_EINVAL;
    g->fs_id = o->fs_id;
    g->created = o->time;

    /* Invalidate whatever was there before touching the rest. */
    memset(blk, 0, BSIZE);
    if (fmt_write(port, 0, blk) || fmt_write(port, total - 1, blk) || port->flush(port->ctx))
        return -N2D_EIO;
    for (b = 1; b < g->data_start; b++) {
        r = fmt_write(port, b, blk);
        if (r)
            return r;
    }
    n2_make_jheader(fs, blk, 1);
    r = fmt_write(port, g->j_start, blk);
    if (r)
        return r;
    r = fmt_bitmap(port, blk, g->bbm_start, g->bbm_blocks, g->data_start, total - 1);
    if (r)
        return r;
    r = fmt_bitmap(port, blk, g->ibm_start, g->ibm_blocks, 2, g->inodes);
    if (r)
        return r;
    memset(&root, 0, sizeof root);
    root.mode = N2D_S_IFDIR | 0755;
    root.nlink = 2;
    root.parent = N2FS_ROOT_INO;
    root.gen = 1;
    root.atime = root.mtime = root.ctime = o->time;
    memset(blk, 0, BSIZE);
    n2_iencode(blk + N2FS_ROOT_INO * INODE_SIZE, &root);
    r = fmt_write(port, g->itab_start, blk);
    if (r)
        return r;
    memset(blk, 0, BSIZE);
    put32(blk, MAGIC_ORPHAN);
    r = fmt_write(port, g->orphan, blk);
    if (r)
        return r;
    if (port->flush(port->ctx))
        return -N2D_EIO;
    memset(blk, 0, BSIZE);
    encode_super(fs->crc_table, g, blk);
    if (fmt_write(port, total - 1, blk) || fmt_write(port, 0, blk) || port->flush(port->ctx))
        return -N2D_EIO;
    return 0;
}

int n2fs_format(const struct n2fs_port *port, const struct n2fs_format_opts *opts)
{
    static const struct n2fs_format_opts defaults;
    struct n2fs *fs = port->alloc(port->ctx, sizeof *fs);
    uint8_t *blk = port->alloc(port->ctx, BSIZE);
    int r = -N2D_ENOMEM;

    if (fs && blk) {
        memset(fs, 0, sizeof *fs);
        n2_crc_init(fs->crc_table);
        r = do_format(port, fs, blk, opts ? opts : &defaults);
    }
    if (blk)
        port->free(port->ctx, blk);
    if (fs)
        port->free(port->ctx, fs);
    return r;
}

/* ---- mount ---- */

static void *zalloc(struct n2fs *fs, size_t n)
{
    void *p = fs->port.alloc(fs->port.ctx, n);
    if (p)
        memset(p, 0, n);
    return p;
}

static void release(struct n2fs *fs, void *p)
{
    if (p)
        fs->port.free(fs->port.ctx, p);
}

static void destroy(struct n2fs *fs)
{
    struct held *h;
    uint32_t i;
    if (fs->bufs)
        for (i = 0; i < fs->nbufs; i++)
            release(fs, fs->bufs[i].data);
    for (i = 0; i < HELD_BUCKETS; i++)
        while ((h = fs->held[i]) != 0) {
            fs->held[i] = h->next;
            release(fs, h);
        }
    release(fs, fs->bufs);
    release(fs, fs->bhash);
    release(fs, fs->txn);
    release(fs, fs->pending);
    release(fs, fs->log_home);
    release(fs, fs->log_next);
    release(fs, fs->log_hash);
    release(fs, fs->scratch);
    release(fs, fs->descbuf);
    release(fs, fs);
}

static uint32_t pow2_at_least(uint32_t n)
{
    uint32_t p = 1;
    while (p < n)
        p <<= 1;
    return p;
}

static int alloc_state(struct n2fs *fs, uint32_t cache_blocks)
{
    uint32_t credits = OP_CREDITS(fs->g.bbm_blocks), i, n;

    if (cache_blocks == 0)
        cache_blocks = 256;
    if (cache_blocks < 2 * credits)
        cache_blocks = 2 * credits;
    if (cache_blocks > fs->g.total + 2 * credits)
        cache_blocks = fs->g.total + 2 * credits;
    fs->lru.next = fs->lru.prev = &fs->lru;
    fs->log_cap = fs->g.j_blocks - 1;
    /* A transaction must fit in the empty log and leave room in the cache. */
    fs->txn_max = fs->log_cap - ceil_div(fs->log_cap, DESC_ENTRIES);
    if (fs->txn_max > cache_blocks - 32)
        fs->txn_max = cache_blocks - 32;
    n = pow2_at_least(cache_blocks);
    fs->bhash_mask = n - 1;
    fs->bhash = zalloc(fs, n * sizeof fs->bhash[0]);
    fs->bufs = zalloc(fs, cache_blocks * sizeof fs->bufs[0]);
    fs->txn = zalloc(fs, fs->txn_max * sizeof fs->txn[0]);
    fs->pending = zalloc(fs, fs->g.total / 8 + 1);
    fs->pend_lo = 0xFFFFFFFFu;
    n = pow2_at_least(fs->log_cap);
    fs->log_hash_mask = n - 1;
    fs->log_hash = zalloc(fs, n * sizeof fs->log_hash[0]);
    fs->log_home = zalloc(fs, fs->log_cap * sizeof fs->log_home[0]);
    fs->log_next = zalloc(fs, fs->log_cap * sizeof fs->log_next[0]);
    if (!fs->bhash || !fs->bufs || !fs->txn || !fs->pending || !fs->log_hash || !fs->log_home || !fs->log_next)
        return -N2D_ENOMEM;
    fs->nbufs = cache_blocks;
    for (i = 0; i < cache_blocks; i++) {
        fs->bufs[i].data = fs->port.alloc(fs->port.ctx, BSIZE);
        if (!fs->bufs[i].data)
            return -N2D_ENOMEM;
        fs->bufs[i].prev = &fs->lru;
        fs->bufs[i].next = fs->lru.next;
        fs->lru.next->prev = &fs->bufs[i];
        fs->lru.next = &fs->bufs[i];
    }
    return 0;
}

static int count_free(struct n2fs *fs, uint32_t start, uint32_t bits, uint32_t *out)
{
    struct buf *b = 0;
    uint32_t i, n = 0;
    int r;
    for (i = 0; i < bits; i++) {
        if (i % BITS_PER_BLOCK == 0) {
            n2_put(fs, b);
            r = n2_get(fs, start + i / BITS_PER_BLOCK, GET_READ, &b);
            if (r)
                return r;
        }
        if ((i & 7) == 0 && i + 8 <= bits && b->data[(i % BITS_PER_BLOCK) >> 3] == 0xFF) {
            i += 7;
            continue;
        }
        if (!(b->data[(i % BITS_PER_BLOCK) >> 3] >> (i & 7) & 1))
            n++;
    }
    n2_put(fs, b);
    *out = n;
    return 0;
}

/* Finish the journal replay and the unlinks that were waiting for a close. */
static int recover(struct n2fs *fs)
{
    struct buf *b;
    uint32_t i, ino;
    int r;

    /* Never reuse the number of a transaction that may be half written. */
    fs->next_seq++;
    if (fs->log_head) {
        r = n2_checkpoint(fs);
    } else {
        n2_make_jheader(fs, fs->scratch, fs->next_seq);
        r = fs->port.write(fs->port.ctx, fs->g.j_start * SECS_PER_BLOCK, 1, fs->scratch) ? -N2D_EIO : 0;
    }
    if (!r)
        r = n2_dev_flush(fs);
    for (i = 1; !r && i <= ORPHAN_SLOTS; i++) {
        r = n2_get(fs, fs->g.orphan, GET_READ, &b);
        if (r)
            break;
        ino = get32(b->data + 4 * i);
        if (get32(b->data) != MAGIC_ORPHAN)
            r = -N2D_EIO;
        n2_put(fs, b);
        if (r || !ino)
            continue;
        r = n2_begin(fs, 0);
        if (!r)
            r = n2_orphan_drop(fs, ino);
    }
    return r;
}

static int do_mount(struct n2fs *fs, uint32_t cache_blocks)
{
    struct inode root;
    int r = -N2D_EIO;
    uint32_t last = fs->port.sectors / SECS_PER_BLOCK;

    if (last < MIN_BLOCKS)
        return -N2D_EINVAL;
    if (last > MAX_BLOCKS)
        last = MAX_BLOCKS;
    if (!fs->port.read(fs->port.ctx, 0, 1, fs->scratch))
        r = n2_parse_super(fs->crc_table, fs->scratch, fs->port.sectors, &fs->g);
    if (r) {
        if (fs->port.read(fs->port.ctx, (last - 1) * SECS_PER_BLOCK, 1, fs->scratch))
            return -N2D_EIO;
        r = n2_parse_super(fs->crc_table, fs->scratch, fs->port.sectors, &fs->g);
        if (r)
            return r;
    }
    r = alloc_state(fs, cache_blocks);
    if (r)
        return r;
    r = n2_log_scan(fs);
    if (r)
        return r;
    fs->rotor = fs->g.data_start;
    fs->ino_hint = 1;
    r = count_free(fs, fs->g.bbm_start, fs->g.total, &fs->free_blocks);
    if (!r)
        r = count_free(fs, fs->g.ibm_start, fs->g.inodes, &fs->free_inodes);
    if (!r && !fs->ro)
        r = recover(fs);
    if (!r)
        r = n2_iget(fs, N2FS_ROOT_INO, &root);
    if (!r && (!is_dir(&root) || root.nlink < 2))
        r = -N2D_EIO;
    return r;
}

int n2fs_mount(const struct n2fs_port *port, const struct n2fs_mount_opts *opts, struct n2fs **out)
{
    struct n2fs *fs = port->alloc(port->ctx, sizeof *fs);
    int r = -N2D_ENOMEM;

    *out = 0;
    if (!fs)
        return r;
    memset(fs, 0, sizeof *fs);
    fs->port = *port;
    fs->ro = opts && (opts->flags & N2FS_MOUNT_RDONLY);
    n2_crc_init(fs->crc_table);
    fs->scratch = zalloc(fs, BSIZE);
    fs->descbuf = zalloc(fs, BSIZE);
    if (fs->scratch && fs->descbuf)
        r = do_mount(fs, opts ? opts->cache_blocks : 0);
    if (r) {
        destroy(fs);
        return r;
    }
    *out = fs;
    return 0;
}

int n2fs_unmount(struct n2fs *fs)
{
    struct n2fs_port port = fs->port;
    int r = 0;
    if (port.lock)
        port.lock(port.ctx);
    if (!fs->ro) {
        r = n2_commit(fs);
        if (!r)
            r = n2_checkpoint(fs);
        if (!r)
            r = n2_dev_flush(fs);
    }
    destroy(fs);
    if (port.unlock)
        port.unlock(port.ctx);
    return r;
}
