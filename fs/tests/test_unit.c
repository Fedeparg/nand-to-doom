/* Edge cases. test_unit [long] */
#include "../n2fs_int.h"
#include "testlib.h"
#include "icheck.h"

static struct ramdev d;
static struct n2fs_port port;
static struct n2fs *fs;

#define NAME(s) (s), strlen(s)
#define ROOT N2FS_ROOT_INO

static void clean(void)
{
    int r = check_image(&d, 0, 0);
    if (r)
        DIE("%d problems", r);
}

static void start(uint32_t sectors, uint32_t inodes, uint32_t journal)
{
    struct n2fs_format_opts fo;
    memset(&fo, 0, sizeof fo);
    fo.inodes = inodes;
    fo.journal_blocks = journal;
    ram_init(&d, sectors);
    ram_port(&d, &port);
    CHECK_EQ(n2fs_format(&port, &fo), 0);
    clean();
    CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
}

static void remount(void)
{
    CHECK_EQ(n2fs_unmount(fs), 0);
    clean();
    CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
}

static void finish(void)
{
    CHECK_EQ(n2fs_unmount(fs), 0);
    clean();
    ram_free(&d);
}

/* Lose everything after the last flush, without unmounting. */
static void power_cut(void)
{
    struct wrec *log = d.log;
    size_t n = d.nlog, i;
    while (n && log[n - 1].sector != FLUSH_MARK)
        n--;
    d.recording = 0;
    /* kill the instance: fail its first write, so that it is poisoned */
    d.fail_write = 1;
    d.fail_flush = 1;
    n2fs_unmount(fs);
    d.fail_write = d.fail_flush = 0;
    ram_undo(&d, 0);
    d.undoing = 0;
    for (i = 0; i < n; i++)
        if (log[i].sector != FLUSH_MARK)
            ram_poke(&d, log[i].sector, log[i].data);
    free(d.log);
    d.log = 0;
    d.nlog = d.caplog = 0;
    clean();
    CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
}

static void record(void)
{
    d.recording = 1;
    d.undoing = 1;
}

static uint32_t mk(uint32_t dir, const char *name)
{
    uint32_t ino;
    CHECK_EQ(n2fs_create(fs, dir, NAME(name), 0644, 0, 0, 0, &ino), 0);
    return ino;
}

static uint32_t mkd(uint32_t dir, const char *name)
{
    uint32_t ino;
    CHECK_EQ(n2fs_mkdir(fs, dir, NAME(name), 0755, 0, 0, &ino), 0);
    return ino;
}

static struct n2fs_statfs sf(void)
{
    struct n2fs_statfs s;
    n2fs_statfs(fs, &s);
    return s;
}

static struct n2fs_attr attr(uint32_t ino)
{
    struct n2fs_attr a;
    CHECK_EQ(n2fs_getattr(fs, ino, &a), 0);
    return a;
}

static int lookup(uint32_t dir, const char *name)
{
    uint32_t ino;
    int r = n2fs_lookup(fs, dir, NAME(name), &ino);
    return r ? r : (int)ino;
}

static void test_format(void)
{
    struct n2fs_format_opts fo;
    uint8_t *copy;
    ram_init(&d, 128 * 8 - 1);
    ram_port(&d, &port);
    CHECK_EQ(n2fs_format(&port, 0), -N2D_EINVAL);
    ram_free(&d);
    ram_init(&d, 128 * 8);         /* the smallest */
    ram_port(&d, &port);
    memset(&fo, 0, sizeof fo);
    fo.journal_blocks = 10;
    CHECK_EQ(n2fs_format(&port, &fo), -N2D_EINVAL);
    CHECK_EQ(n2fs_format(&port, 0), 0);
    copy = malloc((size_t)d.sectors * 512);
    memcpy(copy, d.mem, (size_t)d.sectors * 512);
    CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
    mk(ROOT, "x");
    remount();
    CHECK(lookup(ROOT, "x") > 0);
    CHECK_EQ(n2fs_unmount(fs), 0);
    /* Formatting again leaves nothing of the old one, and is deterministic. */
    memset(d.mem, 0xE5, (size_t)d.sectors * 512);
    CHECK_EQ(n2fs_format(&port, 0), 0);
    CHECK(memcmp(copy, d.mem, (size_t)d.sectors * 512) == 0);
    free(copy);
    /* Mount falls back to the backup superblock; fsck reports the damage. */
    memset(d.mem, 0, 512);
    CHECK_EQ(check_image(&d, 1, 0), 1);
    CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
    CHECK_EQ(n2fs_unmount(fs), 0);
    memset(d.mem + (size_t)d.sectors * 512 - 4096, 0, 512);
    CHECK_EQ(n2fs_mount(&port, 0, &fs), -N2D_EINVAL);
    CHECK_EQ(check_image(&d, 1, 0), 1);
    ram_free(&d);
}

static void test_full(void)
{
    static uint8_t buf[100000];
    struct n2fs_statfs s0, s;
    uint32_t ino, big, i, off = 0, dir;
    int32_t r;
    char n[300];

    start(3000, 64, 0);
    s0 = sf();
    big = mk(ROOT, "big");
    dir = mkd(ROOT, "d");
    do {
        r = n2fs_write(fs, big, off, buf, sizeof buf);
        CHECK(r > 0 || r == -N2D_ENOSPC);
        if (r > 0)
            off += (uint32_t)r;
    } while (r > 0);
    s = sf();
    CHECK_EQ(s.free_blocks, 0);
    CHECK_EQ(attr(big).size, off);
    CHECK_EQ(off & 4095, 0);
    /* No block left: anything that needs one fails and changes nothing. */
    CHECK_EQ(n2fs_create(fs, dir, NAME("f"), 0644, 0, 0, 0, &ino), -N2D_ENOSPC);
    CHECK_EQ(n2fs_mkdir(fs, dir, NAME("f"), 0755, 0, 0, &ino), -N2D_ENOSPC);
    CHECK_EQ(n2fs_link(fs, big, dir, NAME("f")), -N2D_ENOSPC);
    CHECK_EQ(n2fs_rename(fs, ROOT, NAME("big"), dir, NAME("f")), -N2D_ENOSPC);
    CHECK_EQ(sf().free_inodes, s.free_inodes);
    /* The root directory still has room, and overwriting needs nothing. */
    mk(ROOT, "empty");
    CHECK_EQ(n2fs_write(fs, big, 5, "abc", 3), 3);
    CHECK_EQ(n2fs_rename(fs, ROOT, NAME("big"), ROOT, NAME("large")), 0);
    /* Space freed in the same transaction is usable at once. */
    CHECK_EQ(n2fs_truncate(fs, big, off - 4096), 0);
    CHECK_EQ(n2fs_create(fs, dir, NAME("f"), 0644, 0, 0, 0, &ino), 0);
    CHECK_EQ(n2fs_write(fs, big, off, "abc", 3), -N2D_ENOSPC);
    remount();
    CHECK_EQ(n2fs_unlink(fs, ROOT, NAME("large")), 0);
    CHECK_EQ(n2fs_unlink(fs, ROOT, NAME("empty")), 0);
    CHECK_EQ(n2fs_unlink(fs, dir, NAME("f")), 0);
    CHECK_EQ(n2fs_rmdir(fs, ROOT, NAME("d")), 0);
    CHECK_EQ(sf().free_blocks, s0.free_blocks);
    CHECK_EQ(sf().free_inodes, s0.free_inodes);
    /* Out of inodes. */
    for (i = 0; ; i++) {
        sprintf(n, "i%u", i);
        r = n2fs_create(fs, ROOT, NAME(n), 0644, 0, 0, 0, &ino);
        if (r)
            break;
    }
    CHECK_EQ(r, -N2D_ENOSPC);
    CHECK_EQ(i, s0.free_inodes);
    finish();
}

static void test_max_size(void)
{
    static const uint32_t offs[] = { 0, 14 * 4096 - 1, 14 * 4096, 1038 * 4096 - 1, 1038 * 4096, 2062 * 4096 - 1,
                                     1073741824u, 2147483647u, N2FS_MAX_SIZE - 1 };
    struct n2fs_statfs s0;
    uint32_t ino, i;
    char c;

    start(8000, 64, 0);
    ino = mk(ROOT, "sparse");
    s0 = sf();
    for (i = 0; i < sizeof offs / sizeof offs[0]; i++) {
        c = (char)('A' + i);
        CHECK_EQ(n2fs_write(fs, ino, offs[i], &c, 1), 1);
        CHECK_EQ(attr(ino).size, (uint64_t)offs[i] + 1);
    }
    CHECK_EQ(n2fs_write(fs, ino, N2FS_MAX_SIZE, "x", 1), -N2D_EFBIG);
    CHECK_EQ(n2fs_write(fs, ino, N2FS_MAX_SIZE - 1, "Iz", 2), 1);
    CHECK_EQ(n2fs_truncate(fs, ino, (uint64_t)N2FS_MAX_SIZE + 1), -N2D_EFBIG);
    remount();
    for (i = 0; i < sizeof offs / sizeof offs[0]; i++) {
        CHECK_EQ(n2fs_read(fs, ino, offs[i], &c, 1), 1);
        CHECK_EQ(c, 'A' + i);
    }
    CHECK_EQ(n2fs_read(fs, ino, 3000000000u, &c, 1), 1);
    CHECK_EQ(c, 0);
    CHECK_EQ(n2fs_read(fs, ino, N2FS_MAX_SIZE, &c, 1), 0);
    for (i = sizeof offs / sizeof offs[0]; i--; ) {
        CHECK_EQ(n2fs_truncate(fs, ino, offs[i]), 0);
        CHECK_EQ(n2fs_sync(fs), 0);
        clean();
    }
    CHECK_EQ(sf().free_blocks, s0.free_blocks);
    CHECK_EQ(n2fs_truncate(fs, ino, N2FS_MAX_SIZE), 0);   /* one big hole */
    CHECK_EQ(attr(ino).blocks, 0);
    finish();
}

static void test_deep(void)
{
    uint32_t dir = ROOT, first = 0, i, up;
    const uint32_t depth = 1000;
    start(16000, 1100, 0);
    for (i = 0; i < depth; i++) {
        dir = mkd(dir, "sub");
        if (!i)
            first = dir;
    }
    remount();
    /* A cycle through the whole chain must be noticed. */
    CHECK_EQ(n2fs_rename(fs, ROOT, NAME("sub"), dir, NAME("loop")), -N2D_EINVAL);
    CHECK_EQ(n2fs_lookup(fs, dir, "..", 2, &up), 0);
    CHECK_EQ(n2fs_rename(fs, up, NAME("sub"), ROOT, NAME("tip")), 0);
    CHECK_EQ(n2fs_lookup(fs, dir, "..", 2, &up), 0);
    CHECK_EQ(up, ROOT);
    CHECK_EQ(n2fs_rename(fs, ROOT, NAME("sub"), dir, NAME("sub")), 0);
    CHECK_EQ(attr(ROOT).nlink, 3);
    CHECK_EQ(lookup(dir, "sub"), first);
    finish();
}

static void test_rename(void)
{
    uint32_t a, b, f, g, h;
    char longname[256];
    start(4000, 0, 0);
    a = mkd(ROOT, "a");
    b = mkd(ROOT, "b");
    f = mk(a, "f");
    g = mk(b, "g");
    CHECK_EQ(n2fs_rename(fs, ROOT, NAME("a"), ROOT, NAME("a")), 0);
    CHECK_EQ(n2fs_rename(fs, ROOT, NAME("a"), a, NAME("x")), -N2D_EINVAL);
    CHECK_EQ(n2fs_rename(fs, ROOT, NAME("a"), ROOT, NAME("b")), -N2D_ENOTEMPTY);
    CHECK_EQ(n2fs_rename(fs, ROOT, NAME("a"), b, NAME("g")), -N2D_ENOTDIR);
    CHECK_EQ(n2fs_rename(fs, a, NAME("f"), ROOT, NAME("b")), -N2D_EISDIR);
    CHECK_EQ(n2fs_rename(fs, ROOT, NAME("."), ROOT, NAME("c")), -N2D_EINVAL);
    CHECK_EQ(n2fs_rename(fs, ROOT, NAME("a"), ROOT, NAME("..")), -N2D_EINVAL);
    CHECK_EQ(n2fs_rename(fs, ROOT, NAME("zz"), ROOT, NAME("c")), -N2D_ENOENT);
    CHECK_EQ(n2fs_rename(fs, f, NAME("zz"), ROOT, NAME("c")), -N2D_ENOTDIR);
    /* Over another file: the old one goes, unless it has more names. */
    CHECK_EQ(n2fs_link(fs, g, ROOT, NAME("g2")), 0);
    CHECK_EQ(n2fs_rename(fs, a, NAME("f"), b, NAME("g")), 0);
    CHECK_EQ(lookup(b, "g"), f);
    CHECK_EQ(lookup(a, "f"), -N2D_ENOENT);
    CHECK_EQ(attr(g).nlink, 1);
    /* Two names of one file: nothing happens and both stay. */
    CHECK_EQ(n2fs_link(fs, f, b, NAME("h")), 0);
    CHECK_EQ(n2fs_rename(fs, b, NAME("h"), b, NAME("g")), 0);
    CHECK_EQ(lookup(b, "h"), f);
    CHECK_EQ(attr(f).nlink, 2);
    /* Directory over an empty directory. */
    CHECK_EQ(n2fs_rename(fs, ROOT, NAME("b"), ROOT, NAME("a")), 0);
    CHECK_EQ(lookup(ROOT, "a"), b);
    CHECK_EQ(n2fs_getattr(fs, a, &(struct n2fs_attr){ 0 }), -N2D_ENOENT);
    CHECK_EQ(attr(ROOT).nlink, 3);
    /* Names. */
    memset(longname, 'n', 256);
    CHECK_EQ(n2fs_create(fs, ROOT, longname, 256, 0644, 0, 0, 0, &h), -N2D_ENAMETOOLONG);
    CHECK_EQ(n2fs_create(fs, ROOT, longname, 255, 0644, 0, 0, 0, &h), 0);
    CHECK_EQ(n2fs_lookup(fs, ROOT, longname, 255, &h), 0);
    CHECK_EQ(n2fs_lookup(fs, ROOT, longname, 254, &h), -N2D_ENOENT);
    CHECK_EQ(n2fs_create(fs, ROOT, "a/b", 3, 0644, 0, 0, 0, &h), -N2D_EINVAL);
    CHECK_EQ(n2fs_create(fs, ROOT, "", 0, 0644, 0, 0, 0, &h), -N2D_EINVAL);
    CHECK_EQ(n2fs_create(fs, ROOT, NAME("q"), N2D_S_IFDIR | 0755, 0, 0, 0, &h), -N2D_EINVAL);
    CHECK_EQ(n2fs_rmdir(fs, ROOT, NAME(".")), -N2D_EINVAL);
    CHECK_EQ(n2fs_unlink(fs, ROOT, NAME("a")), -N2D_EISDIR);
    finish();
}

static void test_open_unlinked(void)
{
    struct n2fs_statfs s0;
    struct n2fs_check_result res;
    struct n2fs_dirent e;
    uint32_t f, dir, i, x, cookie = 0;
    uint32_t inos[1030];
    char buf[8], n[20];

    start(16000, 1200, 0);
    s0 = sf();
    f = mk(ROOT, "f");
    dir = mkd(ROOT, "d");
    CHECK_EQ(n2fs_hold(fs, f), 0);
    CHECK_EQ(n2fs_hold(fs, f), 0);
    CHECK_EQ(n2fs_hold(fs, dir), 0);
    CHECK_EQ(n2fs_unlink(fs, ROOT, NAME("f")), 0);
    CHECK_EQ(n2fs_rmdir(fs, ROOT, NAME("d")), 0);
    CHECK_EQ(n2fs_write(fs, f, 0, "ghost", 5), 5);
    CHECK_EQ(n2fs_release(fs, f), 0);
    CHECK_EQ(n2fs_read(fs, f, 0, buf, 8), 5);
    CHECK_EQ(n2fs_link(fs, f, ROOT, NAME("back")), -N2D_ENOENT);
    CHECK_EQ(n2fs_create(fs, dir, NAME("x"), 0644, 0, 0, 0, &x), -N2D_ENOENT);
    CHECK_EQ(n2fs_readdir(fs, dir, &cookie, &e), 0);
    CHECK_EQ(n2fs_sync(fs), 0);
    CHECK_EQ(check_image(&d, 0, &res), 0);
    CHECK_EQ(res.orphans, 2);
    CHECK_EQ(n2fs_release(fs, f), 0);
    CHECK_EQ(n2fs_release(fs, f), -N2D_EINVAL);
    CHECK_EQ(n2fs_getattr(fs, f, &(struct n2fs_attr){ 0 }), -N2D_ENOENT);
    CHECK_EQ(n2fs_unmount(fs), 0);     /* with d still held */
    CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
    CHECK_EQ(sf().free_inodes, s0.free_inodes);
    CHECK_EQ(sf().free_blocks, s0.free_blocks);
    /* The orphan block has 1023 places. */
    for (i = 0; i < 1024; i++) {
        sprintf(n, "o%u", i);
        inos[i] = mk(ROOT, n);
        CHECK_EQ(n2fs_hold(fs, inos[i]), 0);
        CHECK_EQ(n2fs_unlink(fs, ROOT, NAME(n)), i < 1023 ? 0 : -N2D_ENFILE);
    }
    CHECK_EQ(n2fs_release(fs, inos[500]), 0);
    CHECK_EQ(n2fs_unlink(fs, ROOT, NAME("o1023")), 0);
    remount();
    CHECK_EQ(sf().free_inodes, s0.free_inodes);
    CHECK_EQ(sf().free_blocks, s0.free_blocks);
    finish();
}

/* Entries that exist during the whole scan are seen exactly once. */
static void test_readdir(void)
{
    static int seen[2000];
    struct rng g = { 42 };
    struct n2fs_dirent e;
    uint32_t cookie = 0, i, k = 0;
    char n[40];
    start(20000, 6000, 0);
    for (i = 0; i < 2000; i++) {
        sprintf(n, "stay%u-%0*u", i, (int)below(&g, 20) + 1, 7u);
        mk(ROOT, n);
        sprintf(n, "go%u", i);
        mk(ROOT, n);
    }
    while (n2fs_readdir(fs, ROOT, &cookie, &e) == 1) {
        if (sscanf(e.name, "stay%u-", &i) == 1)
            seen[i]++;
        if (k < 2000 && below(&g, 2)) {
            sprintf(n, "go%u", k++);
            CHECK_EQ(n2fs_unlink(fs, ROOT, NAME(n)), 0);
            sprintf(n, "a-much-longer-new-name-%u", k);
            mk(ROOT, n);
        }
    }
    for (i = 0; i < 2000; i++)
        CHECK_EQ(seen[i], 1);
    finish();
}

static void test_sync(void)
{
    static uint8_t a[50000], b[50000];
    uint32_t f, x;
    start(4000, 0, 200);           /* large enough not to commit by itself */
    memset(a, 'a', sizeof a);
    record();
    f = mk(ROOT, "f");
    CHECK_EQ(n2fs_write(fs, f, 0, a, sizeof a), (long)sizeof a);
    CHECK_EQ(n2fs_fsync(fs, f), 0);
    mk(ROOT, "lost");
    CHECK_EQ(n2fs_truncate(fs, f, 10), 0);
    power_cut();
    CHECK_EQ(lookup(ROOT, "lost"), -N2D_ENOENT);
    CHECK_EQ(n2fs_read(fs, f, 0, b, sizeof b), (long)sizeof b);
    CHECK(memcmp(a, b, sizeof a) == 0);
    /* fsync of an overwrite that changes no metadata but the times */
    record();
    CHECK_EQ(n2fs_write(fs, f, 100, "XYZ", 3), 3);
    CHECK_EQ(n2fs_fsync(fs, f), 0);
    power_cut();
    CHECK_EQ(n2fs_read(fs, f, 99, b, 5), 5);
    CHECK(memcmp(b, "aXYZa", 5) == 0);
    /* Extending never shows old bytes. */
    CHECK_EQ(n2fs_truncate(fs, f, 50), 0);
    CHECK_EQ(n2fs_truncate(fs, f, 200), 0);
    CHECK_EQ(n2fs_read(fs, f, 0, b, 300), 200);
    for (x = 50; x < 200; x++)
        CHECK_EQ(b[x], 0);
    finish();
}

/* A commit that finds the log full empties it first, while its own transaction is open. That
 * checkpoint may write home only what earlier transactions committed: the open one is not in
 * the log yet, and once the header says that the log is empty nothing would complete or undo
 * a part of it. Checked for three such commits, at every sector written. */
static void test_checkpoint(void)
{
    struct ramdev cut, old;        /* the disk after a power cut / before the commit, log replayed */
    struct n2fs_port cp, op;
    struct n2fs *cfs;
    uint32_t hdr, home, dir, x, k, seen = 0;
    size_t bytes = (size_t)3000 * 512, i;
    char n[20];

    start(3000, 200, 100);
    ram_init(&cut, 3000);
    ram_init(&old, 3000);
    ram_port(&cut, &cp);
    ram_port(&old, &op);
    cut.undoing = 1;
    hdr = get32(d.mem + 16) * 8;
    home = get32(d.mem + 24) * 4096;   /* everything from the bitmaps on */
    for (k = 0; seen < 3; k++) {
        CHECK(k < 90);
        memcpy(cut.mem, d.mem, bytes);
        memcpy(old.mem, d.mem, bytes);
        CHECK_EQ(n2fs_mount(&op, 0, &cfs), 0);
        CHECK_EQ(n2fs_unmount(cfs), 0);
        d.nlog = 0;
        d.recording = 1;
        sprintf(n, "d%u", k);      /* no file data, so nothing else is written in place; the */
        dir = mkd(ROOT, n);        /* directory's block is new, the others are in the log */
        mk(dir, "in");
        CHECK_EQ(d.nlog, 0);       /* one transaction */
        CHECK_EQ(n2fs_sync(fs), 0);
        d.recording = 0;
        for (i = 0; i < d.nlog && d.log[i].sector != hdr; i++)
            ;
        if (i == d.nlog)
            continue;              /* there was room */
        seen++;
        for (i = 0; i <= d.nlog; i++) {
            if (i && d.log[i - 1].sector != FLUSH_MARK)
                ram_poke(&cut, d.log[i - 1].sector, d.log[i - 1].data);
            cut.nundo = 0;
            if (i && d.log[i - 1].sector == hdr && memcmp(cut.mem + home, old.mem + home, bytes - home) != 0)
                DIE("commit %u: the checkpoint wrote something that is not committed", k);
            if (check_image(&cut, 0, 0))
                DIE("commit %u: damaged by a cut after sector %u", k, (unsigned)i);
            CHECK_EQ(n2fs_mount(&cp, 0, &cfs), 0);
            if (n2fs_lookup(cfs, ROOT, NAME(n), &x) == 0)
                CHECK_EQ(n2fs_lookup(cfs, x, NAME("in"), &x), 0);
            else
                CHECK(i < d.nlog);
            CHECK_EQ(n2fs_unmount(cfs), 0);
            ram_undo(&cut, 0);
        }
    }
    ram_free(&cut);
    ram_free(&old);
    finish();
}

static void test_readonly(void)
{
    struct n2fs_mount_opts mo;
    uint32_t f;
    char b[8];
    uint8_t *copy;
    size_t bytes = 4000 * 512;
    start(4000, 0, 0);
    f = mk(ROOT, "f");
    CHECK_EQ(n2fs_write(fs, f, 0, "data", 4), 4);
    CHECK_EQ(n2fs_sync(fs), 0);
    copy = malloc(bytes);
    memcpy(copy, d.mem, bytes);        /* the log is not empty here */
    CHECK_EQ(n2fs_unmount(fs), 0);
    memcpy(d.mem, copy, bytes);
    memset(&mo, 0, sizeof mo);
    mo.flags = N2FS_MOUNT_RDONLY;
    CHECK_EQ(n2fs_mount(&port, &mo, &fs), 0);
    CHECK_EQ(lookup(ROOT, "f"), f);
    CHECK_EQ(n2fs_read(fs, f, 0, b, 8), 4);
    CHECK_EQ(n2fs_write(fs, f, 0, b, 1), -N2D_EROFS);
    CHECK_EQ(n2fs_unlink(fs, ROOT, NAME("f")), -N2D_EROFS);
    CHECK_EQ(n2fs_create(fs, ROOT, NAME("g"), 0644, 0, 0, 0, &f), -N2D_EROFS);
    CHECK_EQ(n2fs_sync(fs), 0);
    CHECK_EQ(n2fs_unmount(fs), 0);
    CHECK(memcmp(copy, d.mem, bytes) == 0);
    free(copy);
    ram_free(&d);
}

/* Fail every single device access in turn: errors are reported, nothing
 * leaks, and the image stays consistent with everything synced present. */
static void test_io_errors(void)
{
    static uint8_t buf[60000];
    struct n2fs_mount_opts mo;
    uint32_t keep, f, x;
    long at;
    int kind, r, hit = 1;
    unsigned long tried = 0;
    memset(&mo, 0, sizeof mo);
    for (kind = 0; kind < 3; kind++)
        for (at = 1, hit = 1; hit; at++) {
            start(3000, 64, 68);
            keep = mk(ROOT, "keep");
            CHECK_EQ(n2fs_write(fs, keep, 0, "keep", 4), 4);
            CHECK_EQ(n2fs_unmount(fs), 0);
            *(kind == 0 ? &d.fail_read : kind == 1 ? &d.fail_write : &d.fail_flush) = at;
            r = n2fs_mount(&port, &mo, &fs);
            if (r == 0) {
                n2fs_mkdir(fs, ROOT, NAME("d"), 0755, 0, 0, &x);
                if (n2fs_create(fs, ROOT, NAME("f"), 0644, 0, 0, 0, &f) == 0) {
                    n2fs_write(fs, f, 100, buf, sizeof buf);
                    n2fs_truncate(fs, f, 5000);
                    n2fs_sync(fs);
                    n2fs_rename(fs, ROOT, NAME("f"), ROOT, NAME("g"));
                    n2fs_unlink(fs, ROOT, NAME("g"));
                }
                r = n2fs_unmount(fs);
            }
            hit = d.fail_read == 0 && d.fail_write == 0 && d.fail_flush == 0;
            if (!hit)
                CHECK_EQ(r, 0);
            else if (kind)
                CHECK_EQ(r, -N2D_EIO);     /* a lost write is never silent */
            d.fail_read = d.fail_write = d.fail_flush = 0;
            CHECK_EQ(d.allocs, 0);
            clean();
            CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
            CHECK_EQ(lookup(ROOT, "keep"), keep);
            CHECK_EQ(n2fs_read(fs, keep, 0, buf, 10), 4);
            CHECK(memcmp(buf, "keep", 4) == 0);
            memset(buf, 0, 10);
            finish();
            tried++;
        }
    printf("unit: %lu injected I/O errors\n", tried);
}

static void test_links(uint32_t max)
{
    uint32_t f = 0, i, dir[64];
    char n[20];
    start(80000, 200, 0);
    for (i = 0; i < 64; i++) {
        sprintf(n, "d%u", i);
        dir[i] = mkd(ROOT, n);
    }
    f = mk(ROOT, "f");
    for (i = 1; i < max; i++) {
        sprintf(n, "l%u", i);
        CHECK_EQ(n2fs_link(fs, f, dir[i % 64], NAME(n)), 0);
    }
    if (max == N2FS_LINK_MAX)
        CHECK_EQ(n2fs_link(fs, f, ROOT, NAME("one-more")), -N2D_EMLINK);
    CHECK_EQ(attr(f).nlink, max);
    remount();
    for (i = 1; i < max; i++) {
        sprintf(n, "l%u", i);
        CHECK_EQ(n2fs_unlink(fs, dir[i % 64], NAME(n)), 0);
    }
    for (i = 0; i < 64; i++)
        CHECK_EQ(attr(dir[i]).size, 0);
    CHECK_EQ(n2fs_unlink(fs, ROOT, NAME("f")), 0);
    finish();
}

/* A real file of 1 GiB, on a device that is 1.1 GiB of memory. */
static void test_gib(void)
{
    static uint32_t buf[65536], got[65536];
    uint32_t f, i, k;
    struct n2fs_statfs s0;
    start(2300000, 64, 0);
    s0 = sf();
    f = mk(ROOT, "gib");
    for (i = 0; i < 4096; i++) {
        for (k = 0; k < 65536; k++)
            buf[k] = i * 65536 + k;
        CHECK_EQ(n2fs_write(fs, f, (uint64_t)i << 18, buf, sizeof buf), (long)sizeof buf);
    }
    CHECK_EQ(attr(f).size, 1 << 30);
    remount();
    for (i = 0; i < 4096; i++) {
        CHECK_EQ(n2fs_read(fs, f, (uint64_t)i << 18, got, sizeof got), (long)sizeof got);
        for (k = 0; k < 65536; k++)
            CHECK_EQ(got[k], i * 65536 + k);
    }
    CHECK_EQ(n2fs_unlink(fs, ROOT, NAME("gib")), 0);
    CHECK_EQ(sf().free_blocks, s0.free_blocks);
    finish();
}

/* One wrong thing in an otherwise healthy image: an error, and no more damage. */
static uint8_t *find_name(const char *name)
{
    size_t i, n = strlen(name);
    uint32_t b = get32(d.mem + 56);    /* data_start: not the copies in the journal */
    for (i = (size_t)b * 4096; i + n < (size_t)d.sectors * 512; i++)
        if (memcmp(d.mem + i, name, n) == 0)
            return d.mem + i;
    DIE("no %s", name);
}

static void test_damaged(void)
{
    struct n2fs_dirent e;
    uint32_t cookie, a, b, x;
    uint8_t *itab, *copy;
    char buf[8];
    int r;

    /* the journal header lost, with nothing in the log and with something: the next
     * writable mount writes it, before anything else can go wrong */
    for (x = 0; x < 2; x++) {
        start(3000, 64, 68);
        if (x)
            mk(ROOT, "a");
        CHECK_EQ(n2fs_unmount(fs), 0);
        d.mem[(size_t)get32(d.mem + 16) * 4096 + 9] ^= 1;
        CHECK_EQ(check_image(&d, 1, 0), 1);
        CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
        CHECK_EQ(check_image(&d, 0, 0), 0);
        CHECK_EQ(n2fs_lookup(fs, ROOT, NAME("a"), &a), x ? 0 : -N2D_ENOENT);
        finish();
    }

    /* Header and first descriptor lost: numbering must go on above the old log. If
     * it began again, the second transaction of the old log would follow the first of
     * the new one (same length, next number) and be replayed. */
    start(3000, 64, 68);
    a = mkd(ROOT, "a");
    CHECK_EQ(n2fs_sync(fs), 0);
    mk(ROOT, "b");
    CHECK_EQ(n2fs_sync(fs), 0);
    CHECK_EQ(n2fs_unlink(fs, ROOT, NAME("b")), 0);
    CHECK_EQ(n2fs_unmount(fs), 0);
    d.mem[(size_t)get32(d.mem + 16) * 4096 + 9] ^= 1;
    d.mem[(size_t)(get32(d.mem + 16) + 1) * 4096 + 9] ^= 1;
    CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
    x = mk(a, "f");                /* as many blocks as the first: a, the bitmaps, the inode */
    CHECK_EQ(n2fs_sync(fs), 0);
    copy = malloc((size_t)d.sectors * 512);
    memcpy(copy, d.mem, (size_t)d.sectors * 512);
    CHECK_EQ(n2fs_unmount(fs), 0);
    memcpy(d.mem, copy, (size_t)d.sectors * 512);       /* the power went after the sync */
    free(copy);
    clean();
    CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
    CHECK_EQ(n2fs_lookup(fs, ROOT, NAME("b"), &b), -N2D_ENOENT);
    CHECK_EQ(lookup(a, "f"), x);
    finish();

    /* inode 0 does not exist: nothing ever writes it, not even its generation, so any
     * byte that is not zero is damage, for fsck as for icheck (test_fuzz -s 1000, image 11196) */
    start(3000, 64, 68);
    CHECK_EQ(n2fs_unmount(fs), 0);
    itab = d.mem + (size_t)get32(d.mem + 40) * 4096;
    for (x = 0; x < 128; x++) {
        itab[x] = 1;
        CHECK_EQ(icheck(d.mem, d.sectors, 0, 0) > 0, 1);
        if (check_image(&d, 1, 0) != 1)
            DIE("byte %u of inode 0 is set and fsck does not say so", x);
        itab[x] = 0;
    }
    clean();
    ram_free(&d);

    /* names that would lead out of the directory */
    start(3000, 64, 68);
    mk(ROOT, "..Xetc");
    CHECK_EQ(n2fs_unmount(fs), 0);
    find_name("..Xetc")[2] = '/';
    CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
    for (cookie = 0; (r = n2fs_readdir(fs, ROOT, &cookie, &e)) == 1;)
        CHECK(!memchr(e.name, '/', e.namelen));
    CHECK_EQ(r, -N2D_EIO);
    n2fs_unmount(fs);
    find_name("../etc")[2] = 0;
    CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
    for (cookie = 0; (r = n2fs_readdir(fs, ROOT, &cookie, &e)) == 1;)
        CHECK_EQ(strlen(e.name), e.namelen);
    CHECK_EQ(r, -N2D_EIO);
    n2fs_unmount(fs);
    ram_free(&d);

    /* an entry whose inode says that it has no names: looking at it is harmless */
    start(3000, 64, 68);
    a = mk(ROOT, "a");
    CHECK_EQ(n2fs_unmount(fs), 0);
    itab = d.mem + (size_t)get32(d.mem + 40) * 4096;
    put32(itab + a * 128 + 4, 0);
    CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
    if (n2fs_hold(fs, a) == 0)
        n2fs_release(fs, a);
    mk(ROOT, "b");
    CHECK_EQ(n2fs_sync(fs), 0);
    n2fs_unmount(fs);
    ram_free(&d);

    /* an inode in use that the bitmap calls free must not be given away */
    start(3000, 64, 68);
    a = mk(ROOT, "a");
    CHECK_EQ(n2fs_write(fs, a, 0, "keep", 4), 4);
    CHECK_EQ(n2fs_unmount(fs), 0);
    d.mem[(size_t)get32(d.mem + 32) * 4096 + a / 8] &= (uint8_t)~(1u << a % 8);
    CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
    CHECK_EQ(n2fs_create(fs, ROOT, NAME("b"), 0644, 0, 0, 0, &b), -N2D_EIO);
    CHECK_EQ(n2fs_mkdir(fs, ROOT, NAME("c"), 0755, 0, 0, &x), -N2D_EIO);
    n2fs_unmount(fs);
    CHECK_EQ(n2fs_mount(&port, 0, &fs), 0);
    CHECK_EQ(n2fs_read(fs, a, 0, buf, 8), 4);
    CHECK(memcmp(buf, "keep", 4) == 0);
    n2fs_unmount(fs);
    ram_free(&d);
}

int main(int argc, char **argv)
{
    int full = argc > 1 && strcmp(argv[1], "long") == 0;
    test_format();
    test_full();
    test_max_size();
    test_deep();
    test_rename();
    test_open_unlinked();
    test_readdir();
    test_sync();
    test_checkpoint();
    test_readonly();
    test_io_errors();
    test_damaged();
    test_links(full ? N2FS_LINK_MAX : 3000);
    if (full)
        test_gib();
    printf("unit: all passed%s\n", full ? " (long)" : "");
    return 0;
}
