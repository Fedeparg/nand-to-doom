/* Differential test: random operations on n2fs and on the reference model
 * (and optionally on a host directory).
 * test_diff [-s seed] [-r runs] [-n ops] [-p profile] [-t seconds] [-H hostdir] */
#include <time.h>
#include "driver.h"

static const struct profile profiles[] = {
    /* name     sectors inodes jrnl cache nodes write  offset   sync fill */
    { "mixed",  16384,  512,   0,   0,    150,  70000, 400000,  2,   0 },
    { "tinylog", 4096,  256,   68,  1,    80,   30000, 200000,  3,   0 },
    { "full",    3000,  96,    0,   1,    85,   200000, 300000, 1,   25 },
    { "inodes",  4096,  64,    70,  0,    90,   3000,  20000,   2,   0 },
    { "names",   12000, 3000,  0,   0,    2500, 200,   2000,    1,   0 },
    { "sparse",  30000, 256,   200, 300,  60,   300000, 13000000, 1, 10 },
};
#define NPROF ((int)(sizeof profiles / sizeof profiles[0]))

static unsigned long total_ops, total_enospc, total_host, per_op[16], per_fail[16], remounts, checks;

static void check_clean(struct world *w)
{
    struct n2fs_check_result res;
    int r = check_image(&w->dev, 0, &res);
    if (r)
        DIE("after op %lu (%s): fsck reports %d problems", w->ops, w->what, r);
    checks++;
}

static void run(const struct profile *p, uint64_t seed, unsigned long nops, const char *host, const char *argv0)
{
    struct world w;
    struct n2fs_statfs sf;
    struct n2fs_dirent de;
    unsigned long i;
    uint32_t cookie;
    int k;

    snprintf(die_context, sizeof die_context, "%s -p %s -s %llu -r 1 -n %lu", argv0, p->name,
             (unsigned long long)seed, nops);
    w_init(&w, p, seed);
    w.hostdir = host;
    if (host)
        host_begin(&w);
    for (i = 1; i <= nops; i++) {
        w_step(&w);
        if (i % 500 == 0)
            w_verify(&w);
        if (w.synced && i % 7 == 0)
            check_clean(&w);       /* what a power cut now would leave */
        if (i % 1500 == 0) {
            if (host)
                host_compare(&w);
            w_release_all(&w);
            CHECK_EQ(n2fs_unmount(w.fs), 0);
            check_clean(&w);
            w_mount(&w);
            w_verify(&w);
            remounts++;
        }
    }
    w_verify(&w);
    if (host)
        host_compare(&w);
    w.hostdir = 0;
    /* Delete everything: no block or inode may be lost. */
    w_release_all(&w);
    for (;;) {
        /* Take the first entry of the root, descending into directories. */
        int dir = M_ROOT;
        for (;;) {
            cookie = 2;
            k = n2fs_readdir(w.fs, w.m.n[dir].ino, &cookie, &de);
            CHECK(k >= 0);
            if (k == 0)
                break;
            k = m_lookup(&w.m, dir, de.name, de.namelen);
            CHECK(k > 0);
            if (!m_is_dir(&w.m, k) || w.m.n[k].npages == 0)
                break;
            dir = k;
        }
        if (dir == M_ROOT && w.m.n[M_ROOT].npages == 0)
            break;
        k = m_is_dir(&w.m, k);
        CHECK_EQ(m_remove(&w.m, dir, de.name, de.namelen, k), 0);
        CHECK_EQ(k ? n2fs_rmdir(w.fs, w.m.n[dir].ino, de.name, de.namelen)
                   : n2fs_unlink(w.fs, w.m.n[dir].ino, de.name, de.namelen), 0);
    }
    n2fs_statfs(w.fs, &sf);
    CHECK_EQ(sf.free_blocks, sf.total_blocks);
    CHECK_EQ(sf.free_inodes + 1, sf.total_inodes);
    CHECK_EQ(n2fs_unmount(w.fs), 0);
    check_clean(&w);
    total_ops += w.ops;
    total_enospc += w.enospc;
    total_host += w.hostops;
    for (k = 0; k < OP_COUNT; k++) {
        per_op[k] += w.count[k];
        per_fail[k] += w.failed[k];
    }
    w_free(&w);
}

int main(int argc, char **argv)
{
    uint64_t seed = 1;
    unsigned long runs = 2, nops = 4000, r;
    long secs = 0;
    const char *prof = 0, *host = 0;
    time_t start = time(0);
    int i;

    for (i = 1; i + 1 < argc; i += 2) {
        switch (argv[i][0] == '-' ? argv[i][1] : 0) {
        case 's': seed = strtoull(argv[i + 1], 0, 0); break;
        case 'r': runs = strtoul(argv[i + 1], 0, 0); break;
        case 'n': nops = strtoul(argv[i + 1], 0, 0); break;
        case 'p': prof = argv[i + 1]; break;
        case 't': secs = atol(argv[i + 1]); break;
        case 'H': host = argv[i + 1]; break;
        default: fprintf(stderr, "bad option %s\n", argv[i]); return 2;
        }
    }
    for (r = 0; secs ? time(0) - start < secs : r < runs; r++)
        for (i = 0; i < NPROF; i++)
            if (!prof || strcmp(prof, profiles[i].name) == 0)
                run(&profiles[i], seed + r, nops, host, argv[0]);
    printf("diff%s: %lu operations (%lu ENOSPC, %lu mirrored on the host), %lu remounts, %lu fsck runs: all equal\n",
           host ? " (host)" : "", total_ops, total_enospc, total_host, remounts, checks);
    printf("     ");
    for (i = 0; i < OP_COUNT; i++)
        printf(" %s %lu/%lu", op_names[i], per_op[i] - per_fail[i], per_op[i]);
    printf(" (succeeded/tried)\n");
    return 0;
}
