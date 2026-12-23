#include "model.h"

#define NDIR 14
#define PPB 1024

static size_t str_hash(const char *s, int len)
{
    size_t h = 5381;
    while (len--)
        h = h * 33 + (unsigned char)*s++;
    return h;
}

static const char *intern(const char *s, int len)
{
    static char **tab;             /* open addressing */
    static size_t cap, count;
    size_t i, k, oc = cap;
    char **old = tab;
    if (count * 2 >= cap) {
        cap = cap ? cap * 2 : 1024;
        tab = calloc(cap, sizeof *tab);
        for (i = 0; i < oc; i++) {
            if (!old[i])
                continue;
            for (k = str_hash(old[i], (int)strlen(old[i])) % cap; tab[k]; k = (k + 1) % cap)
                ;
            tab[k] = old[i];
        }
        free(old);
    }
    for (i = str_hash(s, len) % cap; tab[i]; i = (i + 1) % cap)
        if ((int)strlen(tab[i]) == len && memcmp(tab[i], s, (size_t)len) == 0)
            return tab[i];
    tab[i] = malloc((size_t)len + 1);
    memcpy(tab[i], s, (size_t)len);
    tab[i][len] = 0;
    count++;
    return tab[i];
}

/* ---- contents ---- */

static struct mdata *data_new(void)
{
    struct mdata *d = calloc(1, sizeof *d);
    d->refs = 1;
    return d;
}

static void data_drop(struct mdata *d)
{
    if (d && --d->refs == 0) {
        free(d->bytes);
        free(d->mapped);
        free(d);
    }
}

/* Private copy with room for `size` bytes. */
static struct mdata *data_own(struct mnode *n, uint32_t size)
{
    struct mdata *d = n->data;
    uint32_t cap;
    if (d->refs > 1) {
        struct mdata *c = data_new();
        c->size = d->size;
        c->cap = d->cap;
        c->nmapped = d->nmapped;
        c->bytes = malloc(d->cap + 1);
        c->mapped = malloc(d->cap / 4096 + 1);
        if (d->cap) {
            memcpy(c->bytes, d->bytes, d->cap);
            memcpy(c->mapped, d->mapped, d->cap / 4096);
        }
        d->refs--;
        n->data = d = c;
    }
    if (size > d->cap) {
        cap = (size + size / 2 + 4095) / 4096 * 4096;
        d->bytes = realloc(d->bytes, cap);
        d->mapped = realloc(d->mapped, cap / 4096 + 1);
        CHECK(d->bytes && d->mapped);
        memset(d->bytes + d->cap, 0, cap - d->cap);
        memset(d->mapped + d->cap / 4096, 0, cap / 4096 - d->cap / 4096);
        d->cap = cap;
    }
    return d;
}

static int any(const struct mdata *d, uint32_t from, uint32_t to)
{
    uint32_t i;
    for (i = from; i < to && i < d->nmapped; i++)
        if (d->mapped[i])
            return 1;
    return 0;
}

/* Blocks needed to map one more block. */
static uint32_t cost(const struct mdata *d, uint32_t l)
{
    uint32_t c = 1, base;
    if (l < NDIR)
        return c;
    if (l < NDIR + PPB)
        return c + !any(d, NDIR, NDIR + PPB);
    c += !any(d, NDIR + PPB, d->nmapped);
    base = (l - NDIR - PPB) / PPB * PPB + NDIR + PPB;
    return c + !any(d, base, base + PPB);
}

static uint32_t mapped_blocks(const struct mdata *d)
{
    uint32_t i, c = 0, base;
    for (i = 0; i < d->nmapped; i++)
        c += d->mapped[i];
    c += any(d, NDIR, NDIR + PPB);
    c += any(d, NDIR + PPB, d->nmapped);
    for (base = NDIR + PPB; base < d->nmapped; base += PPB)
        c += any(d, base, base + PPB);
    return c;
}

static void set_blocks(struct model *m, struct mnode *n, uint32_t b)
{
    m->free_blocks = m->free_blocks + n->blocks - b;
    n->blocks = b;
}

/* Contiguous pages of a directory (never beyond the single-indirect range here). */
static uint32_t dir_blocks(int pages)
{
    CHECK(pages <= NDIR + PPB);
    return (uint32_t)pages + (pages > NDIR);
}

/* ---- life cycle ---- */

int m_is_dir(const struct model *m, int i) { return (m->n[i].mode & N2D_S_IFMT) == N2D_S_IFDIR; }
int m_is_reg(const struct model *m, int i) { return (m->n[i].mode & N2D_S_IFMT) == N2D_S_IFREG; }

void m_init(struct model *m, int cap, uint32_t blocks, uint32_t inodes, int64_t now)
{
    memset(m, 0, sizeof *m);
    m->cap = cap;
    m->n = calloc((size_t)cap, sizeof *m->n);
    m->total_blocks = m->free_blocks = blocks;
    m->total_inodes = inodes;
    m->free_inodes = inodes - 1;
    m->clock = now;
    m->n[0].used = 1;
    m->n[0].mode = N2D_S_IFDIR | 0755;
    m->n[0].nlink = 2;
    m->n[0].ino = N2FS_ROOT_INO;
    m->n[0].atime = m->n[0].mtime = m->n[0].ctime = now;
    m->next_uid = 1;
}

static void free_pages(struct mnode *n, int from)
{
    int i;
    for (i = from; i < n->npages; i++)
        free(n->pages[i].slot);
    n->npages = from;
}

void m_free(struct model *m)
{
    int i;
    for (i = 0; i < m->cap; i++) {
        data_drop(m->n[i].data);
        free_pages(&m->n[i], 0);
        free(m->n[i].pages);
    }
    free(m->n);
    m->n = 0;
}

void m_clone(struct model *dst, const struct model *src)
{
    int i, p;
    *dst = *src;
    dst->n = malloc((size_t)src->cap * sizeof *dst->n);
    memcpy(dst->n, src->n, (size_t)src->cap * sizeof *dst->n);
    for (i = 0; i < src->cap; i++) {
        struct mnode *n = &dst->n[i];
        if (n->data)
            n->data->refs++;
        if (!n->npages) {
            n->pages = 0;
            continue;
        }
        n->pages = malloc((size_t)n->npages * sizeof *n->pages);
        for (p = 0; p < n->npages; p++) {
            size_t bytes = (size_t)src->n[i].pages[p].nslots * sizeof(struct mslot);
            n->pages[p] = src->n[i].pages[p];
            n->pages[p].slot = malloc(bytes + 1);
            memcpy(n->pages[p].slot, src->n[i].pages[p].slot, bytes);
        }
    }
}

void m_thaw(struct model *m)
{
    int i, p;
    for (i = 0; i < m->cap; i++)
        for (p = 0; p < m->n[i].npages; p++) {
            m->n[i].pages[p].slot = realloc(m->n[i].pages[p].slot, M_SLOTS * sizeof(struct mslot));
            CHECK(m->n[i].pages[p].slot);
        }
}

static void destroy(struct model *m, int i)
{
    struct mnode *n = &m->n[i];
    set_blocks(m, n, 0);
    data_drop(n->data);
    free_pages(n, 0);
    free(n->pages);
    memset(n, 0, sizeof *n);
    m->free_inodes++;
}

static void maybe_destroy(struct model *m, int i)
{
    if (m->n[i].nlink)
        return;
    if (m->n[i].holds)
        m->n[i].orphan = 1;
    else
        destroy(m, i);
}

/* ---- directories ---- */

static int name_err(const char *s, int len)
{
    if (len > 255)
        return -N2D_ENAMETOOLONG;
    if (len == 0 || memchr(s, '/', (size_t)len) || memchr(s, 0, (size_t)len))
        return -N2D_EINVAL;
    return 0;
}

static int dots(const char *s, int len)
{
    return len == 1 && s[0] == '.' ? 1 : len == 2 && s[0] == '.' && s[1] == '.' ? 2 : 0;
}

static struct mslot *find(struct model *m, int dir, const char *name, int len, int *page)
{
    struct mnode *d = &m->n[dir];
    int p, i;
    for (p = 0; p < d->npages; p++)
        for (i = 0; i < d->pages[p].nslots; i++) {
            struct mslot *s = &d->pages[p].slot[i];
            if (s->node >= 0 && s->len == len && memcmp(s->name, name, (size_t)len) == 0) {
                if (page)
                    *page = p;
                return s;
            }
        }
    return 0;
}

/* First page with room, or npages. */
static int room(struct mnode *d, int len)
{
    int p, ns;
    for (p = 0; p < d->npages; p++) {
        struct mpage *g = &d->pages[p];
        ns = g->nslots + (g->live == g->nslots);
        if (ns <= M_SLOTS && 16 + 12 * ns + g->bytes + len <= 4096)
            return p;
    }
    return d->npages;
}

static uint32_t insert_cost(struct mnode *d, int len)
{
    return room(d, len) < d->npages ? 0 : dir_blocks(d->npages + 1) - dir_blocks(d->npages);
}

static void insert(struct model *m, int dir, const char *name, int len, int node)
{
    struct mnode *d = &m->n[dir];
    int p = room(d, len), i;
    struct mpage *g;
    if (p == d->npages) {
        d->pages = realloc(d->pages, (size_t)(p + 1) * sizeof *d->pages);
        memset(&d->pages[p], 0, sizeof d->pages[p]);
        d->pages[p].slot = malloc(M_SLOTS * sizeof(struct mslot));
        d->npages++;
        set_blocks(m, d, dir_blocks(d->npages));
    }
    g = &d->pages[p];
    for (i = 0; i < g->nslots; i++)
        if (g->slot[i].node < 0)
            break;
    if (i == g->nslots)
        g->nslots++;
    g->slot[i].node = node;
    g->slot[i].len = len;
    g->slot[i].name = intern(name, len);
    g->live++;
    g->bytes += len;
}

static void erase(struct model *m, int dir, struct mslot *s, int page)
{
    struct mnode *d = &m->n[dir];
    struct mpage *g = &d->pages[page];
    int n = d->npages;
    g->live--;
    g->bytes -= s->len;
    s->node = -1;
    if (g->live == 0)
        g->nslots = 0;
    if (page == n - 1)
        while (n > 0 && d->pages[n - 1].live == 0)
            n--;
    free_pages(d, n);
    set_blocks(m, d, dir_blocks(n));
}

int m_lookup(struct model *m, int dir, const char *name, int len)
{
    struct mslot *s;
    int e = name_err(name, len);
    if (e)
        return e;
    if (!m_is_dir(m, dir))
        return -N2D_ENOTDIR;
    if (dots(name, len) == 1)
        return dir;
    if (dots(name, len) == 2)
        return m->n[dir].nlink ? m->n[dir].parent : -N2D_ENOENT;
    s = find(m, dir, name, len, 0);
    return s ? s->node : -N2D_ENOENT;
}

/* ---- operations ---- */

static int add_err(struct model *m, int dir, const char *name, int len)
{
    int e = name_err(name, len);
    if (e)
        return e;
    if (!m_is_dir(m, dir))
        return -N2D_ENOTDIR;
    if (dots(name, len))
        return -N2D_EEXIST;
    if (m->n[dir].nlink == 0)
        return -N2D_ENOENT;
    return find(m, dir, name, len, 0) ? -N2D_EEXIST : 0;
}

int m_create(struct model *m, int dir, const char *name, int len, uint32_t mode, uint32_t uid, uint32_t gid,
             uint32_t rdev, const char *target, int tlen)
{
    int e, i;
    struct mnode *n;
    if (target && tlen == 0)
        return -N2D_ENOENT;
    if (target && tlen > 4095)
        return -N2D_ENAMETOOLONG;
    e = add_err(m, dir, name, len);
    if (e)
        return e;
    if (m->free_inodes == 0 || insert_cost(&m->n[dir], len) + (tlen > 64) > m->free_blocks)
        return -N2D_ENOSPC;
    for (i = 0; m->n[i].used; i++)
        CHECK(i + 1 < m->cap);
    n = &m->n[i];
    memset(n, 0, sizeof *n);
    n->used = 1;
    n->uid_ = m->next_uid++;
    n->mode = mode;
    n->uid = uid;
    n->gid = gid;
    n->rdev = rdev;
    n->nlink = 1;
    n->atime = n->mtime = n->ctime = m->clock;
    m->free_inodes--;
    if (m_is_dir(m, i)) {
        n->nlink = 2;
        n->parent = dir;
        m->n[dir].nlink++;
    } else {
        n->data = data_new();
        if (target) {
            data_own(n, (uint32_t)tlen);
            memcpy(n->data->bytes, target, (size_t)tlen);
            n->data->size = (uint32_t)tlen;
            set_blocks(m, n, tlen > 64);
        }
    }
    insert(m, dir, name, len, i);
    m->n[dir].mtime = m->n[dir].ctime = m->clock;
    return i;
}

int m_link(struct model *m, int node, int dir, const char *name, int len)
{
    int e;
    if (m_is_dir(m, node))
        return -N2D_EPERM;
    e = add_err(m, dir, name, len);
    if (e)
        return e;
    if (m->n[node].nlink == 0)
        return -N2D_ENOENT;
    if (insert_cost(&m->n[dir], len) > m->free_blocks)
        return -N2D_ENOSPC;
    insert(m, dir, name, len, node);
    m->n[node].nlink++;
    m->n[node].ctime = m->n[dir].mtime = m->n[dir].ctime = m->clock;
    return 0;
}

int m_remove(struct model *m, int dir, const char *name, int len, int want_dir)
{
    struct mslot *s;
    int e = name_err(name, len), page, i;
    if (e)
        return e;
    if (!m_is_dir(m, dir))
        return -N2D_ENOTDIR;
    if (dots(name, len))
        return !want_dir ? -N2D_EISDIR : dots(name, len) == 1 ? -N2D_EINVAL : -N2D_ENOTEMPTY;
    s = find(m, dir, name, len, &page);
    if (!s)
        return -N2D_ENOENT;
    i = s->node;
    if (want_dir && !m_is_dir(m, i))
        return -N2D_ENOTDIR;
    if (want_dir && m->n[i].npages)
        return -N2D_ENOTEMPTY;
    if (!want_dir && m_is_dir(m, i))
        return -N2D_EISDIR;
    erase(m, dir, s, page);
    m->n[dir].mtime = m->n[dir].ctime = m->n[i].ctime = m->clock;
    if (want_dir) {
        m->n[i].nlink = 0;
        m->n[dir].nlink--;
    } else {
        m->n[i].nlink--;
    }
    maybe_destroy(m, i);
    return 0;
}

int m_rename(struct model *m, int od, const char *on, int ol, int nd, const char *nn, int nl)
{
    struct mslot *s, *t;
    int e, page, i, k, x;
    e = name_err(on, ol);
    if (!e && !m_is_dir(m, od))
        e = -N2D_ENOTDIR;
    if (!e)
        e = name_err(nn, nl);
    if (!e && !m_is_dir(m, nd))
        e = -N2D_ENOTDIR;
    if (e)
        return e;
    if (dots(on, ol) || dots(nn, nl))
        return -N2D_EINVAL;
    s = find(m, od, on, ol, 0);
    if (!s || m->n[nd].nlink == 0)
        return -N2D_ENOENT;
    i = s->node;
    if (m_is_dir(m, i))
        for (k = nd; ; k = m->n[k].parent) {
            if (k == i)
                return -N2D_EINVAL;
            if (k == M_ROOT)
                break;
        }
    t = find(m, nd, nn, nl, 0);
    x = t ? t->node : -1;
    if (x == i)
        return 0;
    if (t) {
        if (m_is_dir(m, i) && !m_is_dir(m, x))
            return -N2D_ENOTDIR;
        if (!m_is_dir(m, i) && m_is_dir(m, x))
            return -N2D_EISDIR;
        if (m_is_dir(m, x) && m->n[x].npages)
            return -N2D_ENOTEMPTY;
        t->node = i;
        m->n[x].ctime = m->clock;
        if (m_is_dir(m, x)) {
            m->n[x].nlink = 0;
            m->n[nd].nlink--;
        } else {
            m->n[x].nlink--;
        }
        maybe_destroy(m, x);
    } else {
        if (insert_cost(&m->n[nd], nl) > m->free_blocks)
            return -N2D_ENOSPC;
        insert(m, nd, nn, nl, i);
    }
    s = find(m, od, on, ol, &page);
    erase(m, od, s, page);
    if (m_is_dir(m, i)) {
        m->n[od].nlink--;
        m->n[nd].nlink++;
        m->n[i].parent = nd;
    }
    m->n[i].ctime = m->clock;
    m->n[od].mtime = m->n[od].ctime = m->clock;
    m->n[nd].mtime = m->n[nd].ctime = m->clock;
    return 0;
}

static int file_err(struct model *m, int node)
{
    if (m_is_dir(m, node))
        return -N2D_EISDIR;
    return m_is_reg(m, node) ? 0 : -N2D_EINVAL;
}

/* Bytes of [off, off + n) that fit, and what they cost (block by block). */
static uint32_t price(struct mdata *d, uint32_t off, uint32_t n, uint32_t budget, uint32_t *used)
{
    uint32_t done = 0, l, c, step, i, end = (off + n + 4095) / 4096;
    uint8_t *save = calloc(end + 1, 1);
    uint32_t old_n = d->nmapped;
    memcpy(save, d->mapped, old_n < end ? old_n : end);
    *used = 0;
    if (d->nmapped < end)
        d->nmapped = end;
    while (done < n) {
        l = (off + done) / 4096;
        step = 4096 - (off + done) % 4096;
        if (step > n - done)
            step = n - done;
        if (!d->mapped[l]) {
            c = cost(d, l);
            if (*used + c > budget)
                break;
            *used += c;
            d->mapped[l] = 1;
        }
        done += step;
    }
    for (i = 0; i < end; i++)
        d->mapped[i] = save[i];
    d->nmapped = old_n;
    free(save);
    return done;
}

long m_write(struct model *m, int node, uint32_t off, const uint8_t *buf, uint32_t n)
{
    struct mnode *f = &m->n[node];
    struct mdata *d;
    uint32_t done = 0, step, used, l, fit;
    int e = file_err(m, node);
    if (e)
        return e;
    if (n == 0)
        return 0;
    while (done < n) {
        d = data_own(f, off + n);
        step = 16 * 4096 - off % 4096;
        if (step > n - done)
            step = n - done;
        fit = price(d, off, step, m->free_blocks, &used);
        if (fit < step) {
            if (step > 4096 - off % 4096)
                step = 4096 - off % 4096;
            if (price(d, off, step, m->free_blocks, &used) < step)
                return done ? (long)done : -N2D_ENOSPC;
        }
        if (done && m->piece)
            m->piece(m->piece_ctx);
        d = data_own(f, off + n);
        for (l = off / 4096; l <= (off + step - 1) / 4096; l++) {
            d->mapped[l] = 1;
            if (l >= d->nmapped)
                d->nmapped = l + 1;
        }
        memcpy(d->bytes + off, buf + done, step);
        off += step;
        done += step;
        if (off > d->size)
            d->size = off;
        set_blocks(m, f, f->blocks + used);
        f->mtime = f->ctime = m->clock;
    }
    CHECK_EQ(f->blocks, mapped_blocks(f->data));
    return (long)done;
}

long m_read(struct model *m, int node, uint32_t off, uint8_t *buf, uint32_t n)
{
    struct mdata *d = m->n[node].data;
    int e = file_err(m, node);
    if (e)
        return e;
    if (off >= d->size)
        return 0;
    if (n > d->size - off)
        n = d->size - off;
    memcpy(buf, d->bytes + off, n);
    return (long)n;
}

int m_truncate(struct model *m, int node, uint32_t size)
{
    struct mnode *f = &m->n[node];
    struct mdata *d;
    uint32_t keep = (size + 4095) / 4096;
    int e = file_err(m, node);
    if (e)
        return e;
    d = data_own(f, size);
    if (size < d->size) {
        memset(d->bytes + size, 0, d->size - size);
        if (d->nmapped > keep) {
            memset(d->mapped + keep, 0, d->nmapped - keep);
            d->nmapped = keep;
        }
    }
    d->size = size;
    set_blocks(m, f, mapped_blocks(d));
    f->mtime = f->ctime = m->clock;
    return 0;
}

void m_set_bytes(struct model *m, int node, const uint8_t *bytes)
{
    struct mnode *n = &m->n[node];
    uint32_t size = n->data->size;
    if (size && memcmp(n->data->bytes, bytes, size) != 0)
        memcpy(data_own(n, size)->bytes, bytes, size);
}

void m_hold(struct model *m, int node)
{
    m->n[node].holds++;
}

void m_release(struct model *m, int node)
{
    if (--m->n[node].holds == 0)
        maybe_destroy(m, node);
}

/* ---- comparison ---- */

static char diff[600];
#define DIFF(...) do { snprintf(diff, sizeof diff, __VA_ARGS__); return diff; } while (0)

static const char *compare_node(struct model *m, struct n2fs *fs, int i, uint32_t ino, data_check data_ok, void *ctx)
{
    static uint8_t *buf;
    static uint32_t cap;
    struct mnode *n = &m->n[i];
    struct n2fs_attr a;
    uint32_t size = m_is_dir(m, i) ? (uint32_t)n->npages * 4096 : n->data->size;
    int r = n2fs_getattr(fs, ino, &a);

    if (r)
        DIFF("getattr(%u) = %d", ino, r);
    if (a.mode != n->mode || a.nlink != n->nlink || a.uid != n->uid || a.gid != n->gid || a.rdev != n->rdev ||
        a.size != size || a.blocks != n->blocks)
        DIFF("inode %u: mode %o/%o nlink %u/%u uid %u/%u gid %u/%u size %u/%u blocks %u/%u (got/expected)", ino, a.mode,
             n->mode, a.nlink, n->nlink, a.uid, n->uid, a.gid, n->gid, (uint32_t)a.size, size, a.blocks, n->blocks);
    if (a.mtime != n->mtime || a.ctime != n->ctime || a.atime != n->atime)
        DIFF("inode %u: times a %lld/%lld m %lld/%lld c %lld/%lld", ino, (long long)a.atime, (long long)n->atime,
             (long long)a.mtime, (long long)n->mtime, (long long)a.ctime, (long long)n->ctime);
    if (size + 1 > cap) {
        cap = size + 65536;
        buf = realloc(buf, cap);
    }
    if (m_is_reg(m, i)) {
        r = n2fs_read(fs, ino, 0, buf, size + 1);
        if (r != (int32_t)size)
            DIFF("inode %u: read %d of %u", ino, r, size);
        if (data_ok) {
            if (!data_ok(ctx, i, buf, size))
                DIFF("inode %u: unacceptable contents", ino);
        } else if (size && memcmp(buf, n->data->bytes, size) != 0) {
            for (r = 0; buf[r] == n->data->bytes[r]; r++)
                ;
            DIFF("inode %u: contents differ at %d", ino, r);
        }
    } else if ((n->mode & N2D_S_IFMT) == N2D_S_IFLNK) {
        r = n2fs_readlink(fs, ino, (char *)buf, size + 1);
        if (r != (int32_t)size || memcmp(buf, n->data->bytes, size) != 0)
            DIFF("inode %u: link target differs", ino);
    }
    return 0;
}

const char *m_compare(struct model *m, struct n2fs *fs, int recovered, data_check data_ok, void *ctx)
{
    uint32_t *inos = calloc((size_t)m->cap, sizeof *inos);
    int *queue = malloc((size_t)m->cap * sizeof *queue);
    int head = 0, tail = 0, i, p, k, r, o;
    uint32_t cookie, fb = m->free_blocks, fi = m->free_inodes;
    struct n2fs_dirent e;
    struct n2fs_statfs sf;
    const char *err;

    inos[0] = N2FS_ROOT_INO;
    queue[tail++] = 0;
    err = compare_node(m, fs, 0, N2FS_ROOT_INO, data_ok, ctx);
    while (!err && head < tail) {
        i = queue[head++];
        cookie = 0;
        for (k = 0; k < 2 && !err; k++) {
            r = n2fs_readdir(fs, inos[i], &cookie, &e);
            if (r != 1 || e.namelen != k + 1 || strcmp(e.name, k ? ".." : ".") != 0 ||
                e.ino != (k ? inos[m->n[i].parent] : inos[i]) || e.type != 4) {
                snprintf(diff, sizeof diff, "directory %u: wrong %s", inos[i], k ? ".." : ".");
                err = diff;
            }
        }
        for (p = 0; p < m->n[i].npages && !err; p++)
            for (k = 0; k < m->n[i].pages[p].nslots && !err; k++) {
                struct mslot *s = &m->n[i].pages[p].slot[k];
                if (s->node < 0)
                    continue;
                r = n2fs_readdir(fs, inos[i], &cookie, &e);
                if (r != 1 || e.namelen != s->len || strcmp(e.name, s->name) != 0 ||
                    e.type != m->n[s->node].mode >> 12) {
                    snprintf(diff, sizeof diff, "directory %u: readdir %d gave '%.200s', expected '%.200s'", inos[i], r,
                             r == 1 ? e.name : "", s->name);
                    err = diff;
                    break;
                }
                o = s->node;
                if (inos[o]) {
                    if (inos[o] != e.ino) {
                        snprintf(diff, sizeof diff, "'%.200s': hard links with different inodes", s->name);
                        err = diff;
                    }
                    continue;
                }
                inos[o] = e.ino;
                if (m_is_dir(m, o))
                    queue[tail++] = o;
                err = compare_node(m, fs, o, e.ino, data_ok, ctx);
            }
        if (!err && (r = n2fs_readdir(fs, inos[i], &cookie, &e)) != 0) {
            snprintf(diff, sizeof diff, "directory %u: extra entry (%d) '%.200s'", inos[i], r, r == 1 ? e.name : "");
            err = diff;
        }
    }
    if (!err) {
        if (recovered)             /* mount has freed the orphans */
            for (i = 0; i < m->cap; i++)
                if (m->n[i].used && m->n[i].orphan) {
                    fb += m->n[i].blocks;
                    fi++;
                }
        n2fs_statfs(fs, &sf);
        if (sf.free_blocks != fb || sf.free_inodes != fi) {
            snprintf(diff, sizeof diff, "statfs: free blocks %u/%u, inodes %u/%u (got/expected)", sf.free_blocks, fb,
                     sf.free_inodes, fi);
            err = diff;
        }
    }
    free(inos);
    free(queue);
    return err;
}
