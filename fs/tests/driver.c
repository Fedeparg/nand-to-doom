#include "driver.h"

const char *const op_names[16] = { "create", "mkdir", "symlink", "link", "unlink", "rmdir", "rename", "write", "read",
                                   "truncate", "setattr", "lookup", "hold", "release", "sync", "" };

#define MAX_HELD 24

void w_mount(struct world *w)
{
    struct n2fs_mount_opts mo;
    int r;
    memset(&mo, 0, sizeof mo);
    mo.cache_blocks = w->p->cache;
    r = n2fs_mount(&w->port, &mo, &w->fs);
    if (r)
        DIE("mount failed: %d", r);
}

void w_init(struct world *w, const struct profile *p, uint64_t seed)
{
    struct n2fs_format_opts fo;
    struct n2fs_statfs sf;
    memset(w, 0, sizeof *w);
    w->p = p;
    w->rng.s = seed;
    ram_init(&w->dev, p->sectors);
    ram_port(&w->dev, &w->port);
    memset(&fo, 0, sizeof fo);
    fo.inodes = p->inodes;
    fo.journal_blocks = p->journal;
    fo.fs_id = seed;
    fo.time = w->dev.clock;
    CHECK_EQ(n2fs_format(&w->port, &fo), 0);
    w_mount(w);
    n2fs_statfs(w->fs, &sf);
    CHECK_EQ(sf.free_blocks, sf.total_blocks);
    m_init(&w->m, (int)p->max_nodes * 2 + 400, sf.total_blocks, sf.total_inodes, w->dev.clock);
    w->held = malloc(MAX_HELD * sizeof *w->held);
    w->wbuf = malloc(p->max_write + 8);
    w->rbuf = malloc(p->max_write + 8);
}

static uint32_t count_nodes(struct world *w)
{
    return w->m.total_inodes - w->m.free_inodes;
}

/* A random live node; of the wanted kind if one is found soon. */
static int pick(struct world *w, int want_dir, int want_reg)
{
    int i, k, best = 0;
    /* Often the same file as last time: histories of one block matter most. */
    if (want_reg && below(&w->rng, 3) == 0 && w->m.n[w->last].used && m_is_reg(&w->m, w->last))
        return w->last;
    for (k = 0; k < 40; k++) {
        i = (int)below(&w->rng, (uint32_t)w->m.cap);
        while (!w->m.n[i].used)
            i = (i + 1) % w->m.cap;
        best = i;
        if ((!want_dir || m_is_dir(&w->m, i)) && (!want_reg || m_is_reg(&w->m, i))) {
            if (want_reg)
                w->last = i;
            return i;
        }
    }
    return want_dir ? 0 : best;
}

static int pick_dir(struct world *w)
{
    return below(&w->rng, 50) ? pick(w, 1, 0) : pick(w, 0, 0);
}

/* A name: from a small pool so that collisions are common; sometimes long,
 * sometimes invalid. */
static int make_name(struct world *w, char *s)
{
    uint32_t k = below(&w->rng, 100);
    int len, i;
    if (k < 88)
        return sprintf(s, "f%u", below(&w->rng, 12 + w->p->max_nodes / 8));
    if (k < 97) {
        len = 1 + (int)below(&w->rng, 255);
        for (i = 0; i < len; i++)
            s[i] = (char)('a' + (len + i * i) % 26);
        s[0] = (char)('A' + below(&w->rng, 4));
        s[len] = 0;
        return len;
    }
    if (k == 97) {
        memset(s, 'x', 256);
        s[256] = 0;
        return 256;
    }
    if (k == 98)
        return sprintf(s, below(&w->rng, 2) ? "." : "..");
    return sprintf(s, below(&w->rng, 2) ? "" : "a/b");
}

/* An existing name in dir if there is one, else a random one. */
static int existing_name(struct world *w, int dir, char *s)
{
    struct mnode *d = &w->m.n[dir];
    int k;
    if (d->npages && below(&w->rng, 10)) {
        struct mpage *g = &d->pages[below(&w->rng, (uint32_t)d->npages)];
        for (k = 0; g->nslots && k < 20; k++) {
            struct mslot *e = &g->slot[below(&w->rng, (uint32_t)g->nslots)];
            if (e->node >= 0) {
                memcpy(s, e->name, (size_t)e->len + 1);
                return e->len;
            }
        }
    }
    return make_name(w, s);
}

static uint32_t pick_offset(struct world *w, int node, uint32_t max)
{
    uint32_t size = w->m.n[node].data ? w->m.n[node].data->size : 0, off;
    switch (below(&w->rng, 4)) {
    case 0:
        off = size;
        break;
    case 1:
        off = below(&w->rng, size + 1);
        break;
    case 2:
        off = below(&w->rng, max + 1) & ~4095u;
        break;
    default:
        off = below(&w->rng, 3) ? below(&w->rng, 70000) : below(&w->rng, max + 1);
    }
    return off > max ? max : off;
}

static void expect(struct world *w, long got, long want)
{
    if (got != want)
        DIE("op %lu: %s: got %ld, the model says %ld", w->ops, w->what, got, want);
}

static uint32_t ino_of(struct world *w, int node)
{
    return w->m.n[node].ino;
}

void w_step(struct world *w)
{
    static const uint8_t weights[OP_COUNT] = { 14, 5, 4, 5, 10, 5, 12, 16, 8, 6, 3, 3, 3, 3, 0 };
    char a[300], b[300], *target;
    int op, dir, dir2, la, lb = 0, node, r;
    uint32_t k, sum = 0, off, n, i, ino = 0, mode;
    long want = 0, got = 0;
    struct n2fs_attr at;
    struct rng *g = &w->rng;

    w->ops++;
    w->synced = 0;
    w->m.clock = ++w->dev.clock;
    if (below(g, 100) < w->p->sync_pct) {
        op = OP_SYNC;
    } else {
        for (i = 0; i < OP_COUNT; i++)
            sum += weights[i];
        k = below(g, sum);
        for (op = 0; k >= weights[op]; op++)
            k -= weights[op];
        if (below(g, 100) < w->p->fill_pct)
            op = OP_WRITE;
        /* Keep the population bounded. */
        if (count_nodes(w) > w->p->max_nodes && op <= OP_SYMLINK)
            op = below(g, 4) ? OP_UNLINK : OP_RMDIR;
    }
    dir = pick_dir(w);
    a[0] = b[0] = 0;
    la = 0;
    dir2 = 0;
    node = 0;
    off = n = 0;
    mode = 0;
    switch (op) {
    case OP_CREATE:
        la = make_name(w, a);
        mode = N2D_S_IFREG | below(g, 07777 + 1);
        n = 0;
        if (!w->hostdir && below(g, 12) == 0) {
            static const uint32_t special[4] = { N2D_S_IFCHR, N2D_S_IFBLK, N2D_S_IFIFO, N2D_S_IFSOCK };
            mode = special[below(g, 4)] | 0600;
            n = rnd(g);
        }
        sprintf(w->what, "create(%d, '%s', %o)", dir, a, mode);
        want = m_create(&w->m, dir, a, la, mode, 5, 6, n, 0, 0);
        got = n2fs_create(w->fs, ino_of(w, dir), a, (size_t)la, mode, 5, 6, n, &ino);
        break;
    case OP_MKDIR:
        la = make_name(w, a);
        mode = N2D_S_IFDIR | 0700 | below(g, 0100);
        sprintf(w->what, "mkdir(%d, '%s')", dir, a);
        want = m_create(&w->m, dir, a, la, mode, 0, 0, 0, 0, 0);
        got = n2fs_mkdir(w->fs, ino_of(w, dir), a, (size_t)la, mode, 0, 0, &ino);
        break;
    case OP_SYMLINK:
        la = make_name(w, a);
        n = below(g, 3) ? 1 + below(g, 80) : below(g, 4098);
        target = malloc(n + 1);
        for (i = 0; i < n; i++)
            target[i] = (char)('a' + (i + w->ops) % 26);
        target[n] = 0;
        mode = N2D_S_IFLNK | 0777;
        sprintf(w->what, "symlink(%d, '%s', %u bytes)", dir, a, n);
        want = m_create(&w->m, dir, a, la, mode, 1, 2, 0, target, (int)n);
        got = n2fs_symlink(w->fs, ino_of(w, dir), a, (size_t)la, target, n, 1, 2, &ino);
        free(target);
        break;
    case OP_LINK:
        node = pick(w, 0, below(g, 10) != 0);
        la = make_name(w, a);
        sprintf(w->what, "link(%d, %d, '%s')", node, dir, a);
        want = m_link(&w->m, node, dir, a, la);
        got = n2fs_link(w->fs, ino_of(w, node), ino_of(w, dir), a, (size_t)la);
        break;
    case OP_UNLINK:
    case OP_RMDIR:
        la = existing_name(w, dir, a);
        if (op == OP_RMDIR && below(g, 2)) {
            /* The entry of an existing directory, to make success likely. */
            node = pick(w, 1, 0);
            if (node && w->m.n[node].nlink) {
                int p, s;
                dir = w->m.n[node].parent;
                for (p = 0; p < w->m.n[dir].npages; p++)
                    for (s = 0; s < w->m.n[dir].pages[p].nslots; s++)
                        if (w->m.n[dir].pages[p].slot[s].node == node)
                            la = sprintf(a, "%s", w->m.n[dir].pages[p].slot[s].name);
            }
        }
        sprintf(w->what, "%s(%d, '%s')", op_names[op], dir, a);
        want = m_remove(&w->m, dir, a, la, op == OP_RMDIR);
        got = op == OP_RMDIR ? n2fs_rmdir(w->fs, ino_of(w, dir), a, (size_t)la)
                             : n2fs_unlink(w->fs, ino_of(w, dir), a, (size_t)la);
        break;
    case OP_RENAME:
        la = existing_name(w, dir, a);
        dir2 = below(g, 3) ? pick_dir(w) : dir;
        lb = below(g, 2) ? existing_name(w, dir2, b) : make_name(w, b);
        sprintf(w->what, "rename(%d, '%s', %d, '%s')", dir, a, dir2, b);
        want = m_rename(&w->m, dir, a, la, dir2, b, lb);
        got = n2fs_rename(w->fs, ino_of(w, dir), a, (size_t)la, ino_of(w, dir2), b, (size_t)lb);
        break;
    case OP_WRITE:
        node = pick(w, 0, below(g, 40) != 0);
        off = pick_offset(w, node, w->p->max_off);
        n = below(g, 3) ? below(g, w->p->max_write < 9000 ? w->p->max_write + 1 : 9000) : below(g, w->p->max_write + 1);
        for (i = 0; i + 4 <= n + 4; i += 4) {
            uint32_t v = rnd(g) | 0x01010101u;   /* no zero bytes: distinguishable from holes */
            memcpy(w->wbuf + i, &v, 4);
        }
        sprintf(w->what, "write(%d, off %u, %u bytes)", node, off, n);
        want = m_write(&w->m, node, off, w->wbuf, n);
        got = n2fs_write(w->fs, ino_of(w, node), off, w->wbuf, n);
        break;
    case OP_READ:
        node = pick(w, 0, below(g, 40) != 0);
        off = pick_offset(w, node, w->p->max_off);
        n = below(g, w->p->max_write + 1);
        sprintf(w->what, "read(%d, off %u, %u bytes)", node, off, n);
        want = m_read(&w->m, node, off, w->wbuf, n);
        got = n2fs_read(w->fs, ino_of(w, node), off, w->rbuf, n);
        if (got == want && got > 0 && memcmp(w->wbuf, w->rbuf, (size_t)got) != 0)
            DIE("op %lu: %s: wrong data", w->ops, w->what);
        break;
    case OP_TRUNC:
        node = pick(w, 0, below(g, 40) != 0);
        n = below(g, 4) ? pick_offset(w, node, w->p->max_off) : 0;
        sprintf(w->what, "truncate(%d, %u)", node, n);
        want = m_truncate(&w->m, node, n);
        got = n2fs_truncate(w->fs, ino_of(w, node), n);
        break;
    case OP_SETATTR:
        node = pick(w, 0, 0);
        memset(&at, 0, sizeof at);
        k = below(g, 32);
        at.mode = rnd(g);
        at.uid = rnd(g);
        at.gid = rnd(g);
        at.atime = rnd(g);
        at.mtime = -(int64_t)rnd(g);
        sprintf(w->what, "setattr(%d, mask %u)", node, k);
        {
            struct mnode *x = &w->m.n[node];
            if (k & N2FS_SET_MODE)
                x->mode = (x->mode & N2D_S_IFMT) | (at.mode & 07777);
            if (k & N2FS_SET_UID)
                x->uid = at.uid;
            if (k & N2FS_SET_GID)
                x->gid = at.gid;
            if (k & N2FS_SET_ATIME)
                x->atime = at.atime;
            if (k & N2FS_SET_MTIME)
                x->mtime = at.mtime;
            x->ctime = w->m.clock;
        }
        got = n2fs_setattr(w->fs, ino_of(w, node), &at, k);
        break;
    case OP_LOOKUP:
        la = existing_name(w, dir, a);
        sprintf(w->what, "lookup(%d, '%s')", dir, a);
        want = m_lookup(&w->m, dir, a, la);
        got = n2fs_lookup(w->fs, ino_of(w, dir), a, (size_t)la, &ino);
        if (want >= 0) {
            expect(w, got, 0);
            expect(w, ino, ino_of(w, (int)want));
            want = 0;
        }
        break;
    case OP_HOLD:
        node = pick(w, 0, below(g, 3) != 0);
        if (w->nheld < MAX_HELD && node) {
            sprintf(w->what, "hold(%d)", node);
            m_hold(&w->m, node);
            got = n2fs_hold(w->fs, ino_of(w, node));
            w->held[w->nheld++] = node;
        }
        break;
    case OP_RELEASE:
        if (w->nheld) {
            k = below(g, (uint32_t)w->nheld);
            node = w->held[k];
            w->held[k] = w->held[--w->nheld];
            sprintf(w->what, "release(%d)", node);
            got = n2fs_release(w->fs, ino_of(w, node));
            m_release(&w->m, node);
        }
        break;
    case OP_SYNC:
        strcpy(w->what, "sync");
        got = below(g, 2) ? n2fs_sync(w->fs) : n2fs_fsync(w->fs, N2FS_ROOT_INO);
        w->synced = 1;
        break;
    }
    w->count[op]++;
    if (want < 0)
        w->failed[op]++;
    if (want == -N2D_ENOSPC)
        w->enospc++;
    if (op <= OP_SYMLINK && want >= 0) {
        expect(w, got, 0);
        r = (int)want;
        w->m.n[r].ino = ino;
        for (i = 0; i < (uint32_t)w->m.cap; i++)
            if ((int)i != r && w->m.n[i].used && w->m.n[i].ino == ino)
                DIE("op %lu: %s: inode %u is already in use", w->ops, w->what, ino);
    } else {
        expect(w, got, want);
    }
    if (w->hostdir)
        host_op(w, op, want, node, dir, a, la, dir2, b, lb, off, n, mode);
}

void w_release_all(struct world *w)
{
    while (w->nheld) {
        int node = w->held[--w->nheld];
        CHECK_EQ(n2fs_release(w->fs, ino_of(w, node)), 0);
        m_release(&w->m, node);
    }
}

void w_verify(struct world *w)
{
    const char *e = m_compare(&w->m, w->fs, 0, 0, 0);
    if (e)
        DIE("after op %lu (%s): %s", w->ops, w->what, e);
}

void w_free(struct world *w)
{
    m_free(&w->m);
    ram_free(&w->dev);
    free(w->held);
    free(w->wbuf);
    free(w->rbuf);
}
