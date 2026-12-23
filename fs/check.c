/* n2fs: full consistency check, and a small repair. The check works on a read-only mount, so it sees the
 * state that the next mount will see (journal applied), without writing.
 * It walks the raw structures itself instead of using inode.c and dir.c. */
#include "n2fs_int.h"

#define F_ALLOC 1u                 /* allocated in the inode bitmap and readable */
#define F_BAD 2u                   /* mapping unusable: do not look inside */
#define F_VISITED 4u               /* directory found in the tree */
#define F_ORPHAN 8u

struct check {
    struct n2fs *fs;
    struct n2fs_check_result *res;
    void (*report)(void *ctx, const char *line);
    void *ctx;
    int problems;
    uint8_t *claimed;              /* bit per block */
    uint8_t *flags;                /* per inode, as are the next three */
    uint8_t *type;
    uint32_t *links;               /* names found */
    uint32_t *queue;               /* directories to visit */
    uint32_t qhead, qtail;
};

/* ---- messages: %u is the only conversion ---- */
static void say(struct check *c, const char *fmt, uint32_t a, uint32_t b, uint32_t d)
{
    char line[200], num[12];
    uint32_t args[3], n = 0, k = 0, v;
    int i;
    if (!c->report)
        return;
    args[0] = a;
    args[1] = b;
    args[2] = d;
    while (*fmt && n < sizeof line - 12) {
        if (fmt[0] == '%' && fmt[1] == 'u') {
            v = k < 3 ? args[k++] : 0;
            i = 0;
            do {
                num[i++] = (char)('0' + v % 10);
                v /= 10;
            } while (v);
            while (i)
                line[n++] = num[--i];
            fmt += 2;
        } else {
            line[n++] = *fmt++;
        }
    }
    line[n] = 0;
    c->report(c->ctx, line);
}

#define MAX_REPORTS 200
static void bad(struct check *c, const char *fmt, uint32_t a, uint32_t b, uint32_t d)
{
    c->problems++;
    if (c->problems <= MAX_REPORTS)
        say(c, fmt, a, b, d);
    else if (c->problems == MAX_REPORTS + 1)
        say(c, "too many problems; the rest are only counted", 0, 0, 0);
}

static int read_block(struct check *c, uint32_t blk, struct buf **b)
{
    return n2_get(c->fs, blk, GET_READ, b);
}

static int bit(const uint8_t *map, uint32_t i)
{
    return map[i >> 3] >> (i & 7) & 1;
}

/* ---- inodes and their blocks ---- */

/* Record that inode ino owns blk. 0 if it must not be looked into. */
static int claim(struct check *c, uint32_t ino, uint32_t blk)
{
    if (!n2_blk_ok(c->fs, blk)) {
        bad(c, "inode %u: block pointer %u out of range", ino, blk, 0);
        return 0;
    }
    if (bit(c->claimed, blk)) {
        bad(c, "inode %u: block %u is already in use by another structure", ino, blk, 0);
        return 0;
    }
    c->claimed[blk >> 3] |= (uint8_t)(1u << (blk & 7));
    return 1;
}

/* Claim an indirect tree. `base` = first file block it maps, `end` = file blocks. */
static int claim_tree(struct check *c, uint32_t ino, uint32_t blk, int level, uint32_t base, uint32_t end,
                      uint32_t *count, uint32_t *holes)
{
    struct buf *b;
    uint32_t i, p, used = 0, span = level ? PTRS_PER_BLOCK : 1;
    int ok = 1;

    if (!claim(c, ino, blk))
        return 0;
    ++*count;
    if (read_block(c, blk, &b)) {
        bad(c, "inode %u: cannot read indirect block %u", ino, blk, 0);
        return 0;
    }
    for (i = 0; i < PTRS_PER_BLOCK; i++) {
        p = get32(b->data + 4 * i);
        if (!p) {
            if (base + i * span < end)
                ++*holes;
            continue;
        }
        used++;
        if (level) {
            ok &= claim_tree(c, ino, p, 0, base + i * PTRS_PER_BLOCK, end, count, holes);
        } else {
            if (base + i >= end) {
                bad(c, "inode %u: file block %u is mapped beyond the end", ino, base + i, 0);
                ok = 0;
            }
            if (claim(c, ino, p))
                ++*count;
            else
                ok = 0;
        }
    }
    n2_put(c->fs, b);
    if (!used)
        bad(c, "inode %u: indirect block %u is empty", ino, blk, 0);
    return ok;
}

static void check_mapping(struct check *c, const struct inode *in, int no_holes)
{
    uint32_t end = (uint32_t)((in->size + BMASK) >> BSHIFT), i, count = 0, holes = 0;
    int ok = 1;

    for (i = 0; i < NDIRECT; i++) {
        if (!in->map[i]) {
            if (i < end)
                holes++;
            continue;
        }
        if (i >= end) {
            bad(c, "inode %u: file block %u is mapped beyond the end", in->ino, i, 0);
            ok = 0;
        }
        if (claim(c, in->ino, in->map[i]))
            count++;
        else
            ok = 0;
    }
    if (in->map[IND])
        ok &= claim_tree(c, in->ino, in->map[IND], 0, NDIRECT, end, &count, &holes);
    else if (end > NDIRECT)
        holes++;
    if (in->map[DIND])
        ok &= claim_tree(c, in->ino, in->map[DIND], 1, NDIRECT + PTRS_PER_BLOCK, end, &count, &holes);
    else if (end > NDIRECT + PTRS_PER_BLOCK)
        holes++;
    if (count != in->blocks)
        bad(c, "inode %u: block count is %u, found %u", in->ino, in->blocks, count);
    if (no_holes && holes) {
        bad(c, "inode %u: %u holes where none are allowed", in->ino, holes, 0);
        ok = 0;
    }
    if (!ok)
        c->flags[in->ino] |= F_BAD;
}

static void check_symlink(struct check *c, const struct inode *in)
{
    struct buf *b;
    uint8_t raw[INLINE_LINK];
    uint32_t i;

    if (in->size == 0 || in->size > N2FS_SYMLINK_MAX) {
        bad(c, "inode %u: bad symlink length", in->ino, 0, 0);
        return;
    }
    if (in->size <= INLINE_LINK) {
        if (in->blocks)
            bad(c, "inode %u: short symlink with blocks", in->ino, 0, 0);
        n2_link_get(in, raw);
        for (i = 0; i < INLINE_LINK; i++)
            if ((raw[i] != 0) != (i < in->size)) {
                bad(c, "inode %u: bad symlink target", in->ino, 0, 0);
                break;
            }
        return;
    }
    check_mapping(c, in, 1);
    if (c->flags[in->ino] & F_BAD)
        return;
    if (read_block(c, in->map[0], &b)) {
        bad(c, "inode %u: cannot read symlink target", in->ino, 0, 0);
        return;
    }
    for (i = 0; i < in->size; i++)
        if (b->data[i] == 0) {
            bad(c, "inode %u: bad symlink target", in->ino, 0, 0);
            break;
        }
    n2_put(c->fs, b);
}

static void check_inode(struct check *c, uint32_t ino, const uint8_t *raw, int allocated)
{
    struct inode in;
    uint32_t i;

    n2_idecode(raw, ino, &in);
    if (!allocated) {              /* the generation outlives the inode, but inode 0 never lived */
        for (i = 0; i < INODE_SIZE; i++)
            if (raw[i] && (ino == 0 || i < 52 || i >= 56)) {
                bad(c, "inode %u: free but not cleared", ino, 0, 0);
                break;
            }
        return;
    }
    c->flags[ino] |= F_ALLOC;
    c->type[ino] = (uint8_t)(in.mode >> 12 & 15);
    if (in.mode & ~(uint32_t)(N2D_S_IFMT | 07777) || get32(raw + 60))
        bad(c, "inode %u: reserved bits set", ino, 0, 0);
    if (in.size > N2FS_MAX_SIZE) {
        bad(c, "inode %u: impossible size", ino, 0, 0);
        c->flags[ino] |= F_BAD;
        return;
    }
    switch (in.mode & N2D_S_IFMT) {
    case N2D_S_IFREG:
        c->res->files++;
        if (in.parent)
            bad(c, "inode %u: regular file with a parent field", ino, 0, 0);
        check_mapping(c, &in, 0);
        break;
    case N2D_S_IFDIR:
        c->res->dirs++;
        if (in.size & BMASK) {
            bad(c, "inode %u: directory size is not a multiple of the block size", ino, 0, 0);
            c->flags[ino] |= F_BAD;
        }
        check_mapping(c, &in, 1);
        break;
    case N2D_S_IFLNK:
        c->res->symlinks++;
        check_symlink(c, &in);
        break;
    case N2D_S_IFCHR:
    case N2D_S_IFBLK:
    case N2D_S_IFIFO:
    case N2D_S_IFSOCK:
        c->res->others++;
        for (i = 0; i < 16; i++)
            if (in.map[i])
                break;
        if (i < 16 || in.size || in.blocks)
            bad(c, "inode %u: special file with data", ino, 0, 0);
        break;
    default:
        bad(c, "inode %u: unknown type, mode %u", ino, in.mode, 0);
        c->flags[ino] |= F_BAD;
    }
}

static int check_inodes(struct check *c)
{
    struct n2fs *fs = c->fs;
    struct buf *bm = 0, *tb = 0;
    uint32_t ino;
    int r;

    for (ino = 0; ino < fs->g.inodes; ino++) {
        if (ino % BITS_PER_BLOCK == 0) {
            n2_put(fs, bm);
            r = read_block(c, fs->g.ibm_start + ino / BITS_PER_BLOCK, &bm);
            if (r) {
                n2_put(fs, tb);
                return r;
            }
        }
        if (ino % INODES_PER_BLOCK == 0) {
            n2_put(fs, tb);
            r = read_block(c, fs->g.itab_start + ino / INODES_PER_BLOCK, &tb);
            if (r) {
                n2_put(fs, bm);
                return r;
            }
        }
        if (ino == 0) {
            if (!bit(bm->data, 0))
                bad(c, "inode bitmap: inode 0 is not reserved", 0, 0, 0);
            check_inode(c, 0, tb->data, 0);
            continue;
        }
        check_inode(c, ino, tb->data + (ino % INODES_PER_BLOCK) * INODE_SIZE, bit(bm->data, ino % BITS_PER_BLOCK));
    }
    n2_put(fs, tb);
    n2_put(fs, bm);
    return 0;
}

/* ---- directories ---- */

/* The name of slot i, already checked to be inside the page. */
struct seen {
    uint32_t hash, where;          /* where = block * 512 + slot + 1; 0 = empty */
};

static int same_name(struct check *c, const struct inode *dir, uint32_t wa, uint32_t wb)
{
    struct buf *a = 0, *b = 0;
    const uint8_t *sa, *sb;
    int same = 0;
    if (!n2_dir_block(c->fs, dir, (wa - 1) >> 9, &a) && !n2_dir_block(c->fs, dir, (wb - 1) >> 9, &b)) {
        sa = a->data + DIR_HDR + ((wa - 1) & 511) * DIR_SLOT;
        sb = b->data + DIR_HDR + ((wb - 1) & 511) * DIR_SLOT;
        same = sa[10] == sb[10] && get16(sa + 8) + sa[10] <= BSIZE && get16(sb + 8) + sb[10] <= BSIZE &&
               memcmp(a->data + get16(sa + 8), b->data + get16(sb + 8), sa[10]) == 0;
    }
    n2_put(c->fs, a);
    n2_put(c->fs, b);
    return same;
}

static int name_ok(const uint8_t *s, uint32_t n)
{
    uint32_t i;
    if (n == 0 || (n == 1 && s[0] == '.') || (n == 2 && s[0] == '.' && s[1] == '.'))
        return 0;
    for (i = 0; i < n; i++)
        if (s[i] == 0 || s[i] == '/')
            return 0;
    return 1;
}

/* One entry. *subdirs counts child directories. */
static void check_entry(struct check *c, uint32_t dir, uint32_t where, uint32_t ino, uint32_t type, uint32_t *subdirs)
{
    if (ino >= c->fs->g.inodes || !(c->flags[ino] & F_ALLOC)) {
        bad(c, "directory %u entry %u: points to free or impossible inode %u", dir, where, ino);
        return;
    }
    if (type != c->type[ino])
        bad(c, "directory %u entry %u: type differs from inode %u", dir, where, ino);
    c->links[ino]++;
    if (c->type[ino] != N2D_S_IFDIR >> 12)
        return;
    ++*subdirs;
    if (c->flags[ino] & F_VISITED) {
        bad(c, "directory %u: linked more than once (again from %u)", ino, dir, 0);
        return;
    }
    c->flags[ino] |= F_VISITED;
    c->queue[c->qtail++] = ino;
}

static void check_dir_blocks(struct check *c, const struct inode *dir, struct seen *tab, uint32_t mask, uint32_t *subdirs)
{
    uint32_t nblk = (uint32_t)(dir->size >> BSHIFT), l, i, j, n, off, len, live, bytes, h, where;
    uint8_t used[BSIZE / 8];
    struct buf *b;
    const uint8_t *s;

    for (l = 0; l < nblk; l++) {
        if (n2_dir_block(c->fs, dir, l, &b)) {
            bad(c, "directory %u: block %u is damaged", dir->ino, l, 0);
            continue;
        }
        memset(used, 0, sizeof used);
        n = get16(b->data + 4);
        live = bytes = 0;
        for (i = 0; i < n; i++) {
            s = b->data + DIR_HDR + i * DIR_SLOT;
            where = l * 512 + i + 1;
            if (get32(s) == 0) {
                for (j = 0; j < DIR_SLOT; j++)
                    if (s[j])
                        break;
                if (j < DIR_SLOT)
                    bad(c, "directory %u entry %u: free slot not cleared", dir->ino, where, 0);
                continue;
            }
            live++;
            off = get16(s + 8);
            len = s[10];
            bytes += len;
            if (off < get16(b->data + 8) || off + len > BSIZE || !name_ok(b->data + off, len)) {
                bad(c, "directory %u entry %u: bad name", dir->ino, where, 0);
                continue;
            }
            for (j = off; j < off + len; j++) {
                if (bit(used, j)) {
                    bad(c, "directory %u entry %u: names overlap", dir->ino, where, 0);
                    break;
                }
                used[j >> 3] |= (uint8_t)(1u << (j & 7));
            }
            h = n2_name_hash(b->data + off, len);
            if (h != get32(s + 4))
                bad(c, "directory %u entry %u: wrong name hash", dir->ino, where, 0);
            for (j = h & mask; tab[j].where; j = (j + 1) & mask)
                if (tab[j].hash == h && same_name(c, dir, tab[j].where, where)) {
                    bad(c, "directory %u entry %u: duplicate name", dir->ino, where, 0);
                    break;
                }
            if (!tab[j].where) {
                tab[j].hash = h;
                tab[j].where = where;
            }
            check_entry(c, dir->ino, where, get32(s), s[11], subdirs);
        }
        if (live != get16(b->data + 6) || bytes != get16(b->data + 10) || get32(b->data + 12))
            bad(c, "directory %u: block %u has wrong counters", dir->ino, l, 0);
        if (live == 0 && (n || l + 1 == nblk))
            bad(c, "directory %u: empty block %u not released", dir->ino, l, 0);
        n2_put(c->fs, b);
    }
}

/* Breadth-first walk from the root. */
static int check_tree(struct check *c)
{
    struct n2fs *fs = c->fs;
    struct inode dir, child;
    struct seen *tab;
    uint32_t ino, subdirs, slots, n, first;

    if (!(c->flags[N2FS_ROOT_INO] & F_ALLOC) || c->type[N2FS_ROOT_INO] != N2D_S_IFDIR >> 12) {
        bad(c, "the root directory is missing", 0, 0, 0);
        return 0;
    }
    c->flags[N2FS_ROOT_INO] |= F_VISITED;
    c->queue[c->qtail++] = N2FS_ROOT_INO;
    while (c->qhead < c->qtail) {
        ino = c->queue[c->qhead++];
        if (n2_iget(fs, ino, &dir)) {
            bad(c, "directory %u: unreadable", ino, 0, 0);
            continue;
        }
        if (ino == N2FS_ROOT_INO && dir.parent != ino)
            bad(c, "directory %u: wrong parent %u", ino, dir.parent, 0);
        subdirs = 0;
        first = c->qtail;
        if (!(c->flags[ino] & F_BAD) && dir.size) {
            /* At most 340 entries per block; keep the table under 3/4 full. */
            slots = 512;
            while (slots < (uint32_t)(dir.size >> BSHIFT) * 512)
                slots <<= 1;
            tab = fs->port.alloc(fs->port.ctx, slots * sizeof *tab);
            if (!tab)
                return -N2D_ENOMEM;
            memset(tab, 0, slots * sizeof *tab);
            check_dir_blocks(c, &dir, tab, slots - 1, &subdirs);
            fs->port.free(fs->port.ctx, tab);
        }
        for (n = first; n < c->qtail; n++)
            if (!n2_iget(fs, c->queue[n], &child) && child.parent != ino)
                bad(c, "directory %u: parent is %u but its name is in %u", child.ino, child.parent, ino);
        if (dir.nlink != 2 + subdirs)
            bad(c, "directory %u: link count is %u, should be %u", ino, dir.nlink, 2 + subdirs);
    }
    return 0;
}

/* ---- everything else ---- */

static int check_orphans(struct check *c)
{
    struct buf *b;
    struct inode in;
    uint32_t i, ino;
    int r = read_block(c, c->fs->g.orphan, &b);
    if (r)
        return r;
    if (get32(b->data) != MAGIC_ORPHAN)
        bad(c, "orphan block: bad magic", 0, 0, 0);
    for (i = 1; i <= ORPHAN_SLOTS; i++) {
        ino = get32(b->data + 4 * i);
        if (!ino)
            continue;
        if (ino >= c->fs->g.inodes || !(c->flags[ino] & F_ALLOC) || (c->flags[ino] & F_ORPHAN) ||
            n2_iget(c->fs, ino, &in) || in.nlink) {
            bad(c, "orphan block: bad entry for inode %u", ino, 0, 0);
            continue;
        }
        c->flags[ino] |= F_ORPHAN;
        c->res->orphans++;
    }
    n2_put(c->fs, b);
    return 0;
}

static void check_links(struct check *c)
{
    struct inode in;
    uint32_t ino;
    for (ino = 1; ino < c->fs->g.inodes; ino++) {
        if (!(c->flags[ino] & F_ALLOC) || ino == N2FS_ROOT_INO)
            continue;
        if (c->links[ino] == 0) {
            if (!(c->flags[ino] & F_ORPHAN))
                bad(c, "inode %u: allocated but has no name", ino, 0, 0);
            else if (c->type[ino] == N2D_S_IFDIR >> 12 && (n2_iget(c->fs, ino, &in) || in.size))
                bad(c, "inode %u: removed directory is not empty", ino, 0, 0);
            continue;
        }
        if (c->type[ino] == N2D_S_IFDIR >> 12)
            continue;              /* checked with the tree */
        if (n2_iget(c->fs, ino, &in))
            bad(c, "inode %u: unreadable", ino, 0, 0);
        else if (in.nlink != c->links[ino])
            bad(c, "inode %u: link count is %u, should be %u", ino, in.nlink, c->links[ino]);
    }
}

static int check_bitmaps(struct check *c)
{
    struct geometry *g = &c->fs->g;
    struct buf *b;
    uint32_t m, i, blk;
    int r, want, have;

    for (m = 0; m < g->bbm_blocks; m++) {
        r = read_block(c, g->bbm_start + m, &b);
        if (r)
            return r;
        for (i = 0; i < BITS_PER_BLOCK; i++) {
            blk = m * BITS_PER_BLOCK + i;
            if (blk >= g->total && (i & 7) == 0 && b->data[i >> 3] == 0xFF) {
                i += 7;
                continue;
            }
            have = bit(b->data, i);
            want = !n2_blk_ok(c->fs, blk) || bit(c->claimed, blk);
            if (n2_blk_ok(c->fs, blk)) {
                if (have)
                    c->res->used_blocks++;
                else
                    c->res->free_blocks++;
            }
            if (have && !want)
                bad(c, "block %u: marked in use but nothing uses it", blk, 0, 0);
            else if (!have && want)
                bad(c, "block %u: in use but marked free", blk, 0, 0);
        }
        n2_put(c->fs, b);
    }
    for (m = 0; m < g->ibm_blocks; m++) {
        r = read_block(c, g->ibm_start + m, &b);
        if (r)
            return r;
        for (i = 0; i < BITS_PER_BLOCK; i++)
            if (m * BITS_PER_BLOCK + i >= g->inodes && !bit(b->data, i)) {
                bad(c, "inode bitmap: bits beyond the last inode are clear", 0, 0, 0);
                break;
            }
        n2_put(c->fs, b);
    }
    return 0;
}

static int check_supers(struct check *c)
{
    struct n2fs *fs = c->fs;
    uint8_t *one = fs->port.alloc(fs->port.ctx, 2 * N2FS_SECTOR_SIZE), *two;
    struct geometry g;
    int r1, r2;

    if (!one)
        return -N2D_ENOMEM;
    two = one + N2FS_SECTOR_SIZE;
    r1 = fs->port.read(fs->port.ctx, 0, 1, one) || n2_parse_super(fs->crc_table, one, fs->port.sectors, &g);
    r2 = fs->port.read(fs->port.ctx, (fs->g.total - 1) * SECS_PER_BLOCK, 1, two) ||
         n2_parse_super(fs->crc_table, two, fs->port.sectors, &g);
    if (r1)
        bad(c, "primary superblock is damaged", 0, 0, 0);
    if (r2)
        bad(c, "backup superblock is damaged", 0, 0, 0);
    if (!r1 && !r2 && memcmp(one, two, N2FS_SECTOR_SIZE) != 0)
        bad(c, "the two superblocks differ", 0, 0, 0);
    fs->port.free(fs->port.ctx, one);
    return 0;
}

static int run(struct check *c, int verbose)
{
    struct n2fs *fs = c->fs;
    int r;

    c->res->journal_txns = fs->log_txns;
    c->res->journal_blocks = fs->log_head;
    if (verbose) {
        say(c, "%u blocks, data from block %u, %u inodes", fs->g.total, fs->g.data_start, fs->g.inodes);
        say(c, "journal: %u blocks, %u committed transactions to replay (%u blocks)", fs->g.j_blocks,
            fs->log_txns, fs->log_head);
        say(c, "checking inodes and blocks", 0, 0, 0);
    }
    if (fs->no_jheader)
        bad(c, "journal header is damaged", 0, 0, 0);
    r = check_supers(c);
    if (!r)
        r = check_inodes(c);
    if (!r && verbose)
        say(c, "checking directories", 0, 0, 0);
    if (!r)
        r = check_tree(c);
    if (!r)
        r = check_orphans(c);
    if (r)
        return r;
    check_links(c);
    if (verbose)
        say(c, "checking bitmaps", 0, 0, 0);
    return check_bitmaps(c);
}

/* Everything here follows from an intact copy or from the log itself. */
int n2fs_repair(const struct n2fs_port *port)
{
    struct n2fs_mount_opts mo;
    struct n2fs *fs;
    struct geometry g;
    uint32_t where[2];
    uint8_t *s;
    int r, i, good = -1, fixed = 0;

    memset(&mo, 0, sizeof mo);
    mo.flags = N2FS_MOUNT_RDONLY;
    r = n2fs_mount(port, &mo, &fs);
    if (r)
        return r;
    s = fs->descbuf;               /* two sectors of it */
    where[0] = 0;
    where[1] = (fs->g.total - 1) * SECS_PER_BLOCK;
    for (i = 0; i < 2 && !r; i++) {
        r = port->read(port->ctx, where[i], 1, s + i * N2FS_SECTOR_SIZE) ? -N2D_EIO : 0;
        if (good < 0 && !n2_parse_super(fs->crc_table, s + i * N2FS_SECTOR_SIZE, port->sectors, &g))
            good = i;
    }
    if (!r && good >= 0 && memcmp(s, s + N2FS_SECTOR_SIZE, N2FS_SECTOR_SIZE) != 0) {
        r = port->write(port->ctx, where[!good], 1, s + good * N2FS_SECTOR_SIZE) ? -N2D_EIO : 0;
        fixed++;
    }
    if (!r && fs->no_jheader) {
        n2_make_jheader(fs, fs->scratch, fs->first_seq);
        r = port->write(port->ctx, fs->g.j_start * SECS_PER_BLOCK, 1, fs->scratch) ? -N2D_EIO : 0;
        fixed++;
    }
    if (!r && fixed && port->flush(port->ctx))
        r = -N2D_EIO;
    n2fs_unmount(fs);
    return r ? r : fixed;
}

int n2fs_check(const struct n2fs_port *port, int verbose,
               void (*report)(void *ctx, const char *line), void *report_ctx,
               struct n2fs_check_result *res)
{
    struct check c;
    struct n2fs_mount_opts mo;
    struct n2fs_check_result dummy;
    uint32_t n;
    int r;

    memset(&c, 0, sizeof c);
    c.res = res ? res : &dummy;
    memset(c.res, 0, sizeof *c.res);
    c.report = report;
    c.ctx = report_ctx;
    memset(&mo, 0, sizeof mo);
    mo.flags = N2FS_MOUNT_RDONLY;
    r = n2fs_mount(port, &mo, &c.fs);
    if (r == -N2D_ENOMEM)
        return r;
    if (r) {
        bad(&c, "cannot be mounted: error %u", (uint32_t)-r, 0, 0);
        return c.problems;
    }
    n = c.fs->g.inodes;
    c.claimed = port->alloc(port->ctx, c.fs->g.total / 8 + 1);
    c.flags = port->alloc(port->ctx, n);
    c.type = port->alloc(port->ctx, n);
    c.links = port->alloc(port->ctx, n * sizeof *c.links);
    c.queue = port->alloc(port->ctx, n * sizeof *c.queue);
    r = -N2D_ENOMEM;
    if (c.claimed && c.flags && c.type && c.links && c.queue) {
        memset(c.claimed, 0, c.fs->g.total / 8 + 1);
        memset(c.flags, 0, n);
        memset(c.type, 0, n);
        memset(c.links, 0, n * sizeof *c.links);
        r = run(&c, verbose);
    }
    if (c.claimed)
        port->free(port->ctx, c.claimed);
    if (c.flags)
        port->free(port->ctx, c.flags);
    if (c.type)
        port->free(port->ctx, c.type);
    if (c.links)
        port->free(port->ctx, c.links);
    if (c.queue)
        port->free(port->ctx, c.queue);
    n2fs_unmount(c.fs);
    return r ? r : c.problems;
}
