/* n2fs: buffer cache, transactions and the write-ahead journal.
 *
 * Every buffer is in one of these states:
 *  - clean: equal to its newest committed image (in the log if it has one there, else at home);
 *  - B_DATA: file data, newer than the disk, may be written in place at any time;
 *  - B_TXN: changed by the running transaction, pinned until commit.
 * After a commit the buffers become clean without being written home, because
 * a cache miss looks in the log first. Home locations are only written by
 * n2_checkpoint. */
#include "n2fs_int.h"

/* ---- CRC-32 ---- */
void n2_crc_init(uint32_t *table)
{
    uint32_t i, k, c;
    for (i = 0; i < 256; i++) {
        c = i;
        for (k = 0; k < 8; k++)
            c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
        table[i] = c;
    }
    for (; i < CRC_TABLE; i++)
        table[i] = table[i - 256] >> 8 ^ table[table[i - 256] & 0xFF];
}

uint32_t n2_crc(const uint32_t *table, const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    /* Four bytes at a time: table[256 * k + b] is b followed by k zero bytes. */
    for (; n >= 4; n -= 4, p += 4) {
        c ^= get32(p);
        c = table[768 + (c & 0xFF)] ^ table[512 + (c >> 8 & 0xFF)] ^ table[256 + (c >> 16 & 0xFF)] ^ table[c >> 24];
    }
    while (n--)
        c = table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* ---- device ---- */
int n2_dev_read(struct n2fs *fs, uint32_t blk, uint8_t *data)
{
    if (blk >= fs->g.total)
        return -N2D_EIO;
    return fs->port.read(fs->port.ctx, blk * SECS_PER_BLOCK, SECS_PER_BLOCK, data) ? -N2D_EIO : 0;
}

int n2_dev_write(struct n2fs *fs, uint32_t blk, const uint8_t *data)
{
    if (blk >= fs->g.total || fs->ro)
        return -N2D_EIO;
    fs->unflushed = 1;
    return fs->port.write(fs->port.ctx, blk * SECS_PER_BLOCK, SECS_PER_BLOCK, data) ? -N2D_EIO : 0;
}

int n2_dev_flush(struct n2fs *fs)
{
    if (fs->port.flush(fs->port.ctx))
        return -N2D_EIO;
    fs->unflushed = 0;
    return 0;
}

/* ---- which blocks have an image in the log ---- */
static uint32_t log_bucket(const struct n2fs *fs, uint32_t blk)
{
    return (blk ^ blk >> 9) & fs->log_hash_mask;
}

/* Position + 1 of the newest image of blk, or 0. Chains are newest first. */
static uint32_t log_find(struct n2fs *fs, uint32_t blk)
{
    uint32_t p = fs->log_hash[log_bucket(fs, blk)];
    while (p && fs->log_home[p - 1] != blk)
        p = fs->log_next[p - 1];
    return p;
}

static void log_insert(struct n2fs *fs, uint32_t blk, uint32_t pos)
{
    uint32_t h = log_bucket(fs, blk);
    fs->log_home[pos] = blk;
    fs->log_next[pos] = fs->log_hash[h];
    fs->log_hash[h] = pos + 1;
}

static void log_clear(struct n2fs *fs)
{
    memset(fs->log_hash, 0, ((size_t)fs->log_hash_mask + 1) * sizeof fs->log_hash[0]);
    memset(fs->log_home, 0, (size_t)fs->log_cap * sizeof fs->log_home[0]);
    fs->log_head = 0;
    fs->log_txns = 0;
}

int n2_logged(struct n2fs *fs, uint32_t blk)
{
    return log_find(fs, blk) != 0;
}

/* ---- LRU list and hash ---- */
static void lru_add(struct n2fs *fs, struct buf *b, int recent)
{
    struct buf *at = recent ? &fs->lru : fs->lru.prev;
    b->prev = at;
    b->next = at->next;
    at->next->prev = b;
    at->next = b;
}

static void lru_del(struct buf *b)
{
    b->prev->next = b->next;
    b->next->prev = b->prev;
    b->prev = b->next = 0;
}

static struct buf *cache_find(struct n2fs *fs, uint32_t blk)
{
    struct buf *b = fs->bhash[blk & fs->bhash_mask];
    while (b && b->blk != blk)
        b = b->hnext;
    return b;
}

static void unhash(struct n2fs *fs, struct buf *b)
{
    struct buf **pp = &fs->bhash[b->blk & fs->bhash_mask];
    while (*pp != b)
        pp = &(*pp)->hnext;
    *pp = b->hnext;
    b->hnext = 0;
    b->flags = 0;
}

static int write_data(struct n2fs *fs, struct buf *b)
{
    int r = n2_dev_write(fs, b->blk, b->data);
    if (r)
        return r;
    b->flags &= ~B_DATA;
    fs->ndata--;
    return 0;
}

int n2_get(struct n2fs *fs, uint32_t blk, int how, struct buf **out)
{
    struct buf *b;
    uint32_t p;
    int r;

    *out = 0;
    if (blk >= fs->g.total)
        return -N2D_EIO;
    b = cache_find(fs, blk);
    if (!b) {
        b = fs->lru.prev;
        if (b == &fs->lru)
            return -N2D_EIO;       /* everything pinned: cannot happen within OP_CREDITS */
        if (b->flags & B_DATA) {
            r = write_data(fs, b);
            if (r)
                return r;
        }
        if (b->flags & B_VALID)
            unhash(fs, b);
        if (how == GET_READ) {
            p = log_find(fs, blk);
            r = n2_dev_read(fs, p ? fs->g.j_start + p : blk, b->data);
            if (r)
                return r;
        }
        b->blk = blk;
        b->flags = B_VALID;
        b->hnext = fs->bhash[blk & fs->bhash_mask];
        fs->bhash[blk & fs->bhash_mask] = b;
    }
    if (how == GET_ZERO)
        memset(b->data, 0, BSIZE);
    if (b->refs == 0 && !(b->flags & B_TXN))
        lru_del(b);
    b->refs++;
    *out = b;
    return 0;
}

void n2_put(struct n2fs *fs, struct buf *b)
{
    if (!b)
        return;
    b->refs--;
    if (b->refs == 0 && !(b->flags & B_TXN))
        lru_add(fs, b, 1);
}

/* The caller holds a reference. */
int n2_dirty_meta(struct n2fs *fs, struct buf *b)
{
    if (b->flags & B_TXN)
        return 0;
    if (fs->ntxn >= fs->txn_max)
        return -N2D_EIO;           /* OP_CREDITS too small: a bug, caught by the tests */
    if (b->flags & B_DATA)
        fs->ndata--;
    b->flags = (b->flags & ~B_DATA) | B_TXN;
    b->txidx = fs->ntxn;
    fs->txn[fs->ntxn++] = b;
    return 0;
}

int n2_dirty_data(struct n2fs *fs, struct buf *b)
{
    if (b->flags & (B_TXN | B_DATA))
        return 0;
    if (n2_logged(fs, b->blk))     /* a replay would undo an in-place write */
        return n2_dirty_meta(fs, b);
    b->flags |= B_DATA;
    fs->ndata++;
    return 0;
}

int n2_in_use(struct n2fs *fs, uint32_t blk)
{
    struct buf *b = cache_find(fs, blk);
    return b && b->refs;
}

/* The block was freed: drop its buffer whatever its state. */
int n2_forget(struct n2fs *fs, uint32_t blk)
{
    struct buf *b = cache_find(fs, blk);
    if (!b)
        return 0;
    if (b->refs)
        return -N2D_EIO;           /* only possible if the image has aliased blocks */
    if (b->flags & B_TXN) {
        struct buf *last = fs->txn[--fs->ntxn];
        fs->txn[b->txidx] = last;
        last->txidx = b->txidx;
    } else {
        lru_del(b);
    }
    if (b->flags & B_DATA)
        fs->ndata--;
    unhash(fs, b);
    lru_add(fs, b, 0);
    return 0;
}

/* ---- transactions ---- */

/* An error half-way through a modification: stop writing for good. */
int n2_fail(struct n2fs *fs)
{
    fs->poisoned = 1;
    return -N2D_EIO;
}

/* Called before the first change of every operation. Makes sure that the
 * operation fits in the running transaction and that need_blocks blocks can be
 * allocated right now. */
int n2_begin(struct n2fs *fs, uint32_t need_blocks)
{
    int r;
    if (fs->ro)
        return -N2D_EROFS;
    if (fs->poisoned)
        return -N2D_EIO;
    if (need_blocks > fs->free_blocks)
        return -N2D_ENOSPC;
    if (fs->ntxn + OP_CREDITS(fs->g.bbm_blocks) > fs->txn_max) {
        r = n2_commit(fs);
        if (r)
            return r;
    }
    if (need_blocks > fs->free_blocks - fs->npending - fs->nquarantined) {
        r = n2_commit(fs);
        if (!r)
            r = n2_checkpoint(fs);
        if (r)
            return r;
    }
    return 0;
}

static uint32_t descriptors(uint32_t n)
{
    uint32_t d = 1;
    while (n > DESC_ENTRIES) {
        n -= DESC_ENTRIES;
        d++;
    }
    return d;
}

static int write_txn(struct n2fs *fs)
{
    uint32_t n = fs->ntxn, d = descriptors(n), di, i, k, pos;
    uint8_t *p = fs->descbuf;
    int r;

    pos = fs->g.j_start + 1 + fs->log_head;
    for (di = 0; di < d; di++) {
        memset(p, 0, BSIZE);
        put32(p, MAGIC_JDESC);
        put32(p + 4, n);
        put64(p + 8, fs->next_seq);
        put64(p + 16, fs->g.fs_id);
        put32(p + 24, di);
        for (k = 0; k < DESC_ENTRIES && di * DESC_ENTRIES + k < n; k++) {
            i = di * DESC_ENTRIES + k;
            put32(p + 32 + 8 * k, fs->txn[i]->blk);
            put32(p + 36 + 8 * k, n2_crc(fs->crc_table, fs->txn[i]->data, BSIZE));
        }
        put32(p + 28, n2_crc(fs->crc_table, p, BSIZE));
        r = n2_dev_write(fs, pos + di, p);
        if (r)
            return r;
    }
    for (i = 0; i < n; i++) {
        r = n2_dev_write(fs, pos + d + i, fs->txn[i]->data);
        if (r)
            return r;
    }
    return 0;
}

/* The running transaction is durable: its frees become usable, except for
 * blocks that a replay of the log would overwrite. */
static void release_pending(struct n2fs *fs)
{
    uint32_t i, bit;
    if (fs->npending) {
        for (i = fs->pend_lo; i <= fs->pend_hi; i++) {
            if (!fs->pending[i])
                continue;
            for (bit = 0; bit < 8; bit++)
                if ((fs->pending[i] >> bit & 1) && n2_logged(fs, i * 8 + bit))
                    fs->nquarantined++;
            fs->pending[i] = 0;
        }
    }
    fs->npending = 0;
    fs->pend_lo = 0xFFFFFFFFu;
    fs->pend_hi = 0;
}

/* Make everything done so far durable. Operation boundaries only. */
int n2_commit(struct n2fs *fs)
{
    uint32_t i, d, need;

    if (fs->poisoned)
        return -N2D_EIO;
    for (i = 0; fs->ndata && i < fs->nbufs; i++)
        if ((fs->bufs[i].flags & B_DATA) && write_data(fs, &fs->bufs[i]))
            return n2_fail(fs);
    if (fs->ntxn) {
        d = descriptors(fs->ntxn);
        need = d + fs->ntxn;
        if (need > fs->log_cap - fs->log_head && n2_checkpoint(fs))
            return n2_fail(fs);
        /* Barrier: data before the metadata that points to it, and the header
         * of an emptied log before the log is overwritten. */
        if (fs->unflushed && n2_dev_flush(fs))
            return n2_fail(fs);
        if (write_txn(fs) || n2_dev_flush(fs))
            return n2_fail(fs);
        for (i = 0; i < fs->ntxn; i++) {
            struct buf *b = fs->txn[i];
            log_insert(fs, b->blk, fs->log_head + d + i);
            b->flags &= ~B_TXN;
            if (b->refs == 0)
                lru_add(fs, b, 1);
        }
        fs->log_head += need;
        fs->log_txns++;
        fs->next_seq++;
        fs->ntxn = 0;
        release_pending(fs);
    } else if (fs->unflushed && n2_dev_flush(fs)) {
        return n2_fail(fs);
    }
    return 0;
}

void n2_make_jheader(struct n2fs *fs, uint8_t *s, uint64_t seq)
{
    memset(s, 0, N2FS_SECTOR_SIZE);
    put32(s, MAGIC_JHDR);
    put64(s + 8, seq);
    put64(s + 16, fs->g.fs_id);
    put32(s + 508, n2_crc(fs->crc_table, s, 508));
}

/* Write the committed images home and empty the log. The running transaction
 * may be open: its buffers are newer than the log, so those are skipped in
 * favour of the image in the log. */
int n2_checkpoint(struct n2fs *fs)
{
    uint32_t pos, blk;
    struct buf *b;
    const uint8_t *data;

    if (fs->poisoned)
        return -N2D_EIO;
    if (fs->log_head == 0)
        return 0;
    for (pos = 0; pos < fs->log_head; pos++) {
        blk = fs->log_home[pos];
        if (blk == 0 || log_find(fs, blk) != pos + 1)
            continue;
        b = cache_find(fs, blk);
        if (b && !(b->flags & B_TXN)) {
            data = b->data;
        } else {
            if (n2_dev_read(fs, fs->g.j_start + 1 + pos, fs->scratch))
                return n2_fail(fs);
            data = fs->scratch;
        }
        if (n2_dev_write(fs, blk, data))
            return n2_fail(fs);
    }
    if (n2_dev_flush(fs))
        return n2_fail(fs);
    n2_make_jheader(fs, fs->scratch, fs->next_seq);
    fs->unflushed = 1;
    if (fs->port.write(fs->port.ctx, fs->g.j_start * SECS_PER_BLOCK, 1, fs->scratch))
        return n2_fail(fs);
    log_clear(fs);
    fs->nquarantined = 0;
    return 0;
}

/* An intact descriptor with index 0? Leaves its checksum field zero. */
static int first_descriptor(struct n2fs *fs, uint8_t *p)
{
    uint32_t crc = get32(p + 28);
    put32(p + 28, 0);
    return get32(p) == MAGIC_JDESC && n2_crc(fs->crc_table, p, BSIZE) == crc && get64(p + 16) == fs->g.fs_id &&
           get32(p + 24) == 0;
}

/* The header is damaged: find start_seq in the log. What stands at its beginning
 * is either newer than the last checkpoint, or older and at home already; then
 * replaying it again changes nothing that was synced (it may undo overwrites of
 * data since then, which were not). If nothing intact stands there, no
 * transaction is committed, and the next number must be new. */
static int find_seq(struct n2fs *fs)
{
    uint32_t i;
    uint64_t seq, max = 0;
    int r;

    for (i = 0; i < fs->log_cap; i++) {
        r = n2_dev_read(fs, fs->g.j_start + 1 + i, fs->descbuf);
        if (r)
            return r;
        if (!first_descriptor(fs, fs->descbuf))
            continue;
        seq = get64(fs->descbuf + 8);
        if (i == 0) {
            fs->next_seq = seq;
            return 0;
        }
        if (seq > max)
            max = seq;
    }
    fs->next_seq = max + 1;
    return 0;
}

/* Try to accept the transaction at log_head. 1 = accepted, 0 = end of log. An
 * intact descriptor with impossible contents is damage, not a power cut: -EIO. */
static int scan_one(struct n2fs *fs)
{
    uint32_t head = fs->log_head, room = fs->log_cap - fs->log_head;
    uint32_t n = 0, d = 1, di, i, k, crc, blk;
    uint8_t *p = fs->descbuf;
    int r, ok = 1;

    for (di = 0; di < d && ok; di++) {
        if (di >= room)
            return 0;
        r = n2_dev_read(fs, fs->g.j_start + 1 + head + di, p);
        if (r)
            return r;
        crc = get32(p + 28);
        put32(p + 28, 0);
        if (get32(p) != MAGIC_JDESC || n2_crc(fs->crc_table, p, BSIZE) != crc ||
            get64(p + 8) != fs->next_seq || get64(p + 16) != fs->g.fs_id || get32(p + 24) != di)
            ok = 0;
        else if (di == 0) {
            n = get32(p + 4);
            if (n == 0 || n >= room || n + descriptors(n) > room)
                return -N2D_EIO;
            d = descriptors(n);
        } else if (get32(p + 4) != n) {
            ok = 0;
        }
        for (k = 0; ok && k < DESC_ENTRIES && di * DESC_ENTRIES + k < n; k++) {
            i = di * DESC_ENTRIES + k;
            blk = get32(p + 32 + 8 * k);
            if (blk < fs->g.bbm_start || blk >= fs->g.total - 1)
                return -N2D_EIO;
            r = n2_dev_read(fs, fs->g.j_start + 1 + head + d + i, fs->scratch);
            if (r)
                return r;
            if (n2_crc(fs->crc_table, fs->scratch, BSIZE) != get32(p + 36 + 8 * k))
                ok = 0;
            else
                fs->log_home[head + d + i] = blk;
        }
    }
    if (!ok) {
        for (i = head; i < fs->log_cap; i++)
            fs->log_home[i] = 0;
        return 0;
    }
    for (i = 0; i < n; i++)
        log_insert(fs, fs->log_home[head + d + i], head + d + i);
    fs->log_head = head + d + n;
    fs->log_txns++;
    fs->next_seq++;
    return 1;
}

/* Mount: read the header and index every committed transaction. Afterwards
 * all reads see the committed state; n2_checkpoint completes the replay. */
int n2_log_scan(struct n2fs *fs)
{
    uint8_t *s = fs->scratch;
    int r;

    log_clear(fs);
    if (fs->port.read(fs->port.ctx, fs->g.j_start * SECS_PER_BLOCK, 1, s))
        return -N2D_EIO;
    if (get32(s) != MAGIC_JHDR || n2_crc(fs->crc_table, s, 508) != get32(s + 508) ||
        get64(s + 16) != fs->g.fs_id) {
        fs->no_jheader = 1;
        r = find_seq(fs);
        if (r)
            return r;
    } else {
        fs->next_seq = get64(s + 8);
    }
    fs->first_seq = fs->next_seq;
    do {
        r = fs->log_head < fs->log_cap ? scan_one(fs) : 0;
    } while (r > 0);
    return r;
}
