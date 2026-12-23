/* Power-cut simulation.
 *
 * A workload runs on a device that records every sector write and flush; the
 * reference model is cloned after every atomic step. Then, for EVERY prefix of
 * the write log, and for random subsets of the writes issued after the last
 * flush (dropped, reordered and torn writes; a block is 8 independent sectors):
 *   1. fsck must find nothing wrong, nor must icheck, which was written apart from it;
 *   2. mount must succeed, and the recovered metadata must be exactly the
 *      model state after some step k, last sync <= k <= step in progress;
 *   3. every byte of every file must come from that same file, from version k
 *      or a later one (so nothing synced is lost, and no foreign or stale block shows);
 * Sectors are also torn inside, although FS.md does not ask for it: some bytes new,
 * the rest old. The same must hold, but for the journal header, the only sector
 * that is overwritten and not checked by something else: fsck reports it, and mount
 * must do without it, whatever it contains and whenever it is lost.
 *   4. some of the recoveries are cut too, at every write, and must recover again;
 *      and now and then the workload itself is cut and goes on from what was recovered.
 *
 * test_crash [-s seed] [-r runs] [-n ops] [-p profile] [-t seconds] [-v variants per cut] */
#include <time.h>
#include "../n2fs_int.h"
#include "driver.h"
#include "icheck.h"

static const struct profile profiles[] = {
    /* name    sectors inodes jrnl cache nodes write offset   sync fill */
    { "small",  3000,   64,   68,  0,    30,   20000, 60000,   8,   0 },
    { "batch",  5000,   128,  200, 0,    50,   30000, 100000,  3,   0 },
    { "reuse",  1400,   64,   110, 0,    12,   30000, 60000,   6,   10 },
    { "wide",   4000,   800,  90,  0,    500,  9000,  30000,   1,   0 },
    { "full",   1500,   64,   68,  0,    30,   60000, 150000,  5,   30 },
    { "sparse", 6000,   64,   100, 0,    25,   50000, 6000000, 6,   10 },
    { "dirs",   4000,   400,  90,  0,    300,  3000,  10000,   2,   0 },
};
#define NPROF ((int)(sizeof profiles / sizeof profiles[0]))
/* Those that write little per operation get longer workloads. */
static const unsigned length[NPROF] = { 1, 2, 2, 5, 1, 2, 3 };

struct state {
    struct model m;
    size_t begin;                  /* log length when the step that led here started */
    int64_t stamp;                 /* newest ctime in the reachable tree */
};

static struct state *st;
static int nst, capst;
static size_t step_begin;
static struct world w;
static unsigned long prefixes, variants, recuts, workloads, generations, torn, headless;
static uint32_t header_sector;

static int64_t model_stamp(struct model *m)
{
    int i;
    int64_t t = 0;
    for (i = 0; i < m->cap; i++)
        if (m->n[i].used && !m->n[i].orphan && m->n[i].ctime > t)
            t = m->n[i].ctime;
    return t;
}

static void snapshot(void *ctx)
{
    (void)ctx;
    if (nst == capst) {
        capst = capst ? capst * 2 : 256;
        st = realloc(st, (size_t)capst * sizeof *st);
    }
    m_clone(&st[nst].m, &w.m);
    st[nst].begin = step_begin;
    st[nst].stamp = model_stamp(&w.m);
    nst++;
}

struct dctx { int k, hi; };

static int data_ok(void *ctx, int node, const uint8_t *got, uint32_t size)
{
    struct dctx *c = ctx;
    const struct mdata *v[64], *d;
    uint32_t uid = st[c->k].m.n[node].uid_, i;
    int n = 0, j, t;

    for (j = c->k; j <= c->hi; j++) {
        const struct mnode *x = &st[j].m.n[node];
        if (!x->used || x->uid_ != uid)
            break;
        d = x->data;
        for (t = 0; t < n; t++)
            if (v[t] == d)
                break;
        if (t == n) {
            CHECK(n < 64);
            v[n++] = d;
        }
    }
    if (size == 0 || memcmp(got, v[0]->bytes, size) == 0)
        return 1;
    for (i = 0; i < size; i++) {
        for (t = 0; t < n; t++)
            if (i < v[t]->size && v[t]->bytes[i] == got[i])
                break;
        if (t == n)
            return 0;
    }
    return 1;
}

static int64_t tree_stamp(struct n2fs *fs, uint32_t dir)
{
    struct n2fs_dirent e;
    struct n2fs_attr a;
    uint32_t cookie = 2;
    int64_t t, s;
    int r;
    CHECK_EQ(n2fs_getattr(fs, dir, &a), 0);
    t = a.ctime;
    while ((r = n2fs_readdir(fs, dir, &cookie, &e)) == 1) {
        if (e.type == 4) {
            s = tree_stamp(fs, e.ino);
        } else {
            CHECK_EQ(n2fs_getattr(fs, e.ino, &a), 0);
            s = a.ctime;
        }
        if (s > t)
            t = s;
    }
    CHECK_EQ(r, 0);
    return t;
}

/* What was written beyond the end of a file before the cut must not appear
 * when the file grows. */
static void grow_all(struct n2fs *fs, uint32_t dir)
{
    static uint8_t buf[8192];
    struct n2fs_dirent e;
    struct n2fs_attr a;
    uint32_t cookie = 2, i;
    while (n2fs_readdir(fs, dir, &cookie, &e) == 1) {
        if (e.type == 4)
            grow_all(fs, e.ino);
        if (e.type != 8)
            continue;
        CHECK_EQ(n2fs_getattr(fs, e.ino, &a), 0);
        CHECK_EQ(n2fs_truncate(fs, e.ino, a.size + 5000), 0);
        CHECK_EQ(n2fs_read(fs, e.ino, a.size, buf, sizeof buf), 5000);
        for (i = 0; i < 5000; i++)
            if (buf[i])
                DIE("inode %u: old bytes appear when the file grows", e.ino);
    }
}

/* Which step was recovered? -1 and *err if none. */
static int match(struct n2fs *fs, int lo, int hi, int64_t *stamp, const char **err)
{
    struct dctx c;
    int k;
    *err = "no step has this timestamp";
    *stamp = tree_stamp(fs, N2FS_ROOT_INO);
    c.hi = hi;
    for (k = hi; k >= lo; k--) {
        if (st[k].stamp != *stamp)
            continue;
        c.k = k;
        *err = m_compare(&st[k].m, fs, 1, data_ok, &c);
        if (!*err)
            return k;
    }
    return -1;
}

/* Cut the power of the running workload, losing some of the writes since the
 * last flush, and go on from the recovered state. In the log this looks like
 * the lost sectors being written back to what they were, then a flush. */
static void crash_and_go_on(const uint8_t *first_image, int lo, struct rng *g)
{
    size_t bytes = (size_t)w.dev.sectors * 512, n = w.dev.nlog, last = 0, i;
    uint8_t *img = malloc(bytes);
    uint32_t s;
    const char *err;
    int64_t stamp;
    int k, x;

    for (i = 0; i < n; i++)
        if (w.dev.log[i].sector == FLUSH_MARK)
            last = i;
    memcpy(img, first_image, bytes);
    for (i = 0; i < n; i++)
        if (w.dev.log[i].sector != FLUSH_MARK && (i < last || below(g, 2)))
            memcpy(img + (size_t)w.dev.log[i].sector * 512, w.dev.log[i].data, 512);
    /* Drop the instance without letting it write anything. */
    w.dev.recording = 0;
    w.dev.fail_write = w.dev.fail_flush = 1;
    n2fs_unmount(w.fs);
    w.dev.fail_write = w.dev.fail_flush = 0;
    w.dev.recording = 1;
    for (s = 0; s < w.dev.sectors; s++)
        if (memcmp(w.dev.mem + (size_t)s * 512, img + (size_t)s * 512, 512) != 0)
            CHECK_EQ(w.port.write(w.port.ctx, s, 1, img + (size_t)s * 512), 0);
    CHECK_EQ(w.port.flush(w.port.ctx), 0);
    free(img);
    w_mount(&w);
    k = match(w.fs, lo, nst - 1, &stamp, &err);
    if (k < 0)
        DIE("generation %lu: the recovered tree matches no step in [%d, %d]: %s", generations, lo, nst - 1, err);
    m_free(&w.m);
    m_clone(&w.m, &st[k].m);
    m_thaw(&w.m);
    w.nheld = 0;
    for (x = 0; x < w.m.cap; x++)
        while (w.m.n[x].used && w.m.n[x].holds)
            m_release(&w.m, x);
    /* Unsynced overwrites may or may not have survived: take what is there. */
    for (x = 0; x < w.m.cap; x++)
        if (w.m.n[x].used && m_is_reg(&w.m, x)) {
            uint32_t size = w.m.n[x].data->size;
            uint8_t *b = malloc(size + 1);
            CHECK_EQ(n2fs_read(w.fs, w.m.n[x].ino, 0, b, size + 1), size);
            m_set_bytes(&w.m, x, b);
            free(b);
        }
    w.synced = 1;
    generations++;
}

/* Write only a part of the sector. */
static void poke_torn(struct ramdev *d, const struct wrec *w, struct rng *g)
{
    uint8_t s[512];
    uint32_t from = below(g, 512), n = 1 + below(g, 512 - from);
    memcpy(s, d->mem + (size_t)w->sector * 512, 512);
    memcpy(s + from, w->data + from, n);
    ram_poke(d, w->sector, s);
    torn++;
}

static int header_ok(const struct ramdev *d)
{
    static uint32_t table[CRC_TABLE];
    const uint8_t *s = d->mem + (size_t)header_sector * 512;
    if (!table[1])
        n2_crc_init(table);
    return n2_crc(table, s, 508) == get32(s + 508);
}

/* The image in d is what a power cut left. Leaves d as it was. */
static void verify(struct ramdev *d, int lo, int hi, int deep, struct rng *g)
{
    struct n2fs_port port;
    struct n2fs_check_result res;
    struct n2fs *fs;
    const char *err;
    size_t mark = d->nundo, i, j;
    int64_t stamp;
    char why[200];
    int k, r;

    k = !header_ok(d);             /* one problem expected */
    headless += k;
    r = check_image(d, k, &res);
    if (r != k)
        DIE("fsck reports %d problems after the cut, not %d", r, k);
    if (icheck(d->mem, d->sectors, why, sizeof why) != k)
        DIE("icheck after the cut: %s", why);
    ram_port(d, &port);
    d->nlog = 0;
    d->recording = deep;
    r = n2fs_mount(&port, 0, &fs);
    d->recording = 0;
    if (r)
        DIE("mount failed after the cut: %d", r);
    k = match(fs, lo, hi, &stamp, &err);
    if (k < 0)
        DIE("the recovered tree matches no step in [%d, %d] (stamp %lld): %s", lo, hi, (long long)stamp, err);
    if (deep || below(g, 20) == 0)
        grow_all(fs, N2FS_ROOT_INO);
    if (deep) {
        /* It must be fully usable, too. */
        uint32_t ino;
        r = n2fs_create(fs, N2FS_ROOT_INO, "after-cut", 9, 0644, 0, 0, 0, &ino);
        CHECK(r == 0 || r == -N2D_ENOSPC);
        if (r == 0) {
            r = n2fs_write(fs, ino, 5000, "hello", 5);
            CHECK(r == 5 || r == -N2D_ENOSPC);
        }
    }
    CHECK_EQ(n2fs_unmount(fs), 0);
    if (deep) {
        r = check_image(d, 0, &res);
        if (r || res.journal_txns || res.orphans)
            DIE("after recovery: %d problems, %u transactions, %u orphans", r, res.journal_txns, res.orphans);
        if (icheck(d->mem, d->sectors, why, sizeof why))
            DIE("icheck after recovery: %s", why);
    }
    ram_undo(d, mark);
    if (deep) {
        /* Cut the recovery itself: every prefix, and a random subset of the unflushed part. */
        struct wrec *log = d->log;
        size_t n = d->nlog, last = 0;
        d->log = 0;
        d->nlog = d->caplog = 0;
        for (i = 0; i <= n; i++) {
            if (i && log[i - 1].sector == FLUSH_MARK)
                last = i;
            for (r = 0; r < 3; r++) {     /* all, some, all but part of the last one */
                for (j = 0; j < i; j++)
                    if (r == 2 && j == i - 1 && log[j].sector != FLUSH_MARK)
                        poke_torn(d, &log[j], g);
                    else if (log[j].sector != FLUSH_MARK && (r != 1 || j < last || below(g, 2)))
                        ram_poke(d, log[j].sector, log[j].data);
                verify(d, lo, hi, 0, g);
                ram_undo(d, mark);
                recuts++;
            }
        }
        free(log);
    }
}

static void run(const struct profile *p, uint64_t seed, unsigned long nops, int nvar, const char *argv0)
{
    struct ramdev pre, base;       /* all writes so far / writes up to the last flush */
    struct rng g;
    struct wrec *log;
    size_t n, cut, i, last = 0;
    unsigned long k;
    int *sync_state;               /* per log position: newest synced state */
    int lo = 0, hi = 0, v, keep, s;
    char ctx[200];

    snprintf(ctx, sizeof ctx, "%s -p %s -s %llu -r 1 -n %lu -v %d", argv0, p->name, (unsigned long long)seed, nops, nvar);
    snprintf(die_context, sizeof die_context, "%s", ctx);
    w_init(&w, p, seed);
    header_sector = w.fs->g.j_start * 8;
    w.m.piece = snapshot;
    CHECK_EQ(n2fs_sync(w.fs), 0);
    ram_init(&pre, p->sectors);
    ram_init(&base, p->sectors);
    memcpy(pre.mem, w.dev.mem, (size_t)p->sectors * 512);
    memcpy(base.mem, w.dev.mem, (size_t)p->sectors * 512);
    w.dev.recording = 1;
    g.s = seed ^ 0xC0FFEE;
    nst = 0;
    step_begin = 0;
    snapshot(0);
    sync_state = calloc(1, sizeof *sync_state);
    n = 0;
    for (k = 1; k <= nops * length[p - profiles]; k++) {
        step_begin = w.dev.nlog;
        if (k % 97 == 0) {         /* a clean remount is a sync as well */
            w_release_all(&w);
            CHECK_EQ(n2fs_unmount(w.fs), 0);
            w_mount(&w);
            w.synced = 1;
        } else if (k % 61 == 0) {
            crash_and_go_on(pre.mem, sync_state[n], &g);
        } else {
            w_step(&w);
        }
        snapshot(0);
        sync_state = realloc(sync_state, (w.dev.nlog + 1) * sizeof *sync_state);
        for (; n < w.dev.nlog; n++)
            sync_state[n + 1] = sync_state[n];
        if (w.synced)
            sync_state[n] = nst - 1;
    }
    w.dev.recording = 0;
    log = w.dev.log;
    n = w.dev.nlog;
    pre.undoing = base.undoing = 1;
    for (cut = 0; cut <= n; cut++) {
        if (cut && log[cut - 1].sector == FLUSH_MARK) {
            for (i = last; i < cut; i++)
                if (log[i].sector != FLUSH_MARK)
                    ram_poke(&base, log[i].sector, log[i].data);
            base.nundo = 0;
            last = cut;
        } else if (cut) {
            ram_poke(&pre, log[cut - 1].sector, log[cut - 1].data);
            pre.nundo = 0;
        }
        lo = sync_state[cut];
        while (hi + 1 < nst && st[hi + 1].begin < cut)
            hi++;
        s = hi > lo ? hi : lo;
        snprintf(die_context, sizeof die_context, "%s (cut %lu of %lu, prefix)", ctx, (unsigned long)cut, (unsigned long)n);
        verify(&pre, lo, s, below(&g, 300) == 0, &g);
        prefixes++;
        if (cut && log[cut - 1].sector == header_sector) {
            /* the header torn while it is written, after all or some of the rest */
            for (v = 0; v < 4; v++) {
                for (i = last; i < cut - 1; i++)
                    if (v < 2 || below(&g, 2))
                        ram_poke(&base, log[i].sector, log[i].data);
                poke_torn(&base, &log[cut - 1], &g);
                verify(&base, lo, s, v == 1, &g);
                ram_undo(&base, 0);
            }
        }
        if (below(&g, 12) == 0) {
            /* the header lost at any time, not only when it is written */
            uint8_t junk[512];
            for (i = 0; i < 512; i++)
                junk[i] = (uint8_t)rnd(&g);
            ram_poke(&pre, header_sector, junk);
            verify(&pre, lo, s, below(&g, 30) == 0, &g);
            ram_undo(&pre, 0);
        }
        for (v = 0; v < nvar && cut > last; v++) {
            snprintf(die_context, sizeof die_context, "%s (cut %lu of %lu, variant %d)", ctx, (unsigned long)cut,
                     (unsigned long)n, v);
            keep = below(&g, 3) ? (int)below(&g, 100) : below(&g, 2) ? 97 : 3;
            for (i = last; i < cut; i++)
                if (log[i].sector != FLUSH_MARK && (v + cut) % 2 && below(&g, 4) == 0)
                    poke_torn(&base, &log[i], &g);
                else if ((int)below(&g, 100) < keep)
                    ram_poke(&base, log[i].sector, log[i].data);
            verify(&base, lo, s, below(&g, 300) == 0, &g);
            ram_undo(&base, 0);
            variants++;
        }
    }
    CHECK(memcmp(pre.mem, w.dev.mem, (size_t)p->sectors * 512) == 0);
    w_release_all(&w);
    CHECK_EQ(n2fs_unmount(w.fs), 0);
    for (i = 0; i < (size_t)nst; i++)
        m_free(&st[i].m);
    free(sync_state);
    ram_free(&pre);
    ram_free(&base);
    w_free(&w);
    workloads++;
}

int main(int argc, char **argv)
{
    uint64_t seed = 1;
    unsigned long runs = 1, nops = 150, r;
    int nvar = 1, i;
    long secs = 0;
    const char *prof = 0;
    time_t start = time(0);

    for (i = 1; i + 1 < argc; i += 2) {
        switch (argv[i][0] == '-' ? argv[i][1] : 0) {
        case 's': seed = strtoull(argv[i + 1], 0, 0); break;
        case 'r': runs = strtoul(argv[i + 1], 0, 0); break;
        case 'n': nops = strtoul(argv[i + 1], 0, 0); break;
        case 'p': prof = argv[i + 1]; break;
        case 't': secs = atol(argv[i + 1]); break;
        case 'v': nvar = atoi(argv[i + 1]); break;
        default: fprintf(stderr, "bad option %s\n", argv[i]); return 2;
        }
    }
    for (r = 0; secs ? time(0) - start < secs : r < runs; r++)
        for (i = 0; i < NPROF; i++)
            if (!prof || strcmp(prof, profiles[i].name) == 0)
                run(&profiles[i], seed + r, nops, nvar, argv[0]);
    free(st);
    printf("crash: %lu workloads, %lu cut points (every prefix), %lu with lost/torn writes, %lu cuts during recovery, "
           "%lu cut and continued, %lu sectors torn inside, %lu times without a journal header: all recovered\n",
           workloads, prefixes, variants, recuts, generations, torn, headless);
    return 0;
}
