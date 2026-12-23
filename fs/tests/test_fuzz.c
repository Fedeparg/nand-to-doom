/* Corrupted images: check, mount and use them. Built with ASan + UBSan.
 * Requirements: no crash, no endless loop (alarm), no access outside the
 * device (the RAM device aborts); and if fsck calls a mutated image clean, then
 * using it must never report an I/O error and must leave it clean. fsck must find
 * something wrong wherever icheck, written apart from it, does.
 * test_fuzz [-s seed] [-n images] [-t seconds] */
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#include <unistd.h>
#include "../n2fs_int.h"
#include "driver.h"
#include "icheck.h"

static const struct profile profiles[] = {
    { "a", 3000, 64,  68, 0, 30, 60000, 6000000, 3, 0 },
    { "b", 4000, 400, 90, 0, 300, 5000, 30000,   1, 0 },
    { "c", 1500, 64,  68, 0, 30, 60000, 150000,  5, 30 },
};

static unsigned long ncheck_clean, ncheck_bad, nmount_ok, nmount_bad, nops, neio;
static uint32_t crc_table[CRC_TABLE];

static void poke32(struct ramdev *d, uint32_t blk, uint32_t off, uint32_t v)
{
    uint8_t s[512];
    memcpy(s, d->mem + (size_t)blk * BSIZE + (off & ~511u), 512);
    put32(s + (off & 508), v);
    ram_poke(d, blk * 8 + off / 512, s);
}

static uint32_t peek32(struct ramdev *d, uint32_t blk, uint32_t off)
{
    return get32(d->mem + (size_t)blk * BSIZE + (off & ~3u));
}

static uint32_t interesting(struct rng *g, const struct geometry *q)
{
    switch (below(g, 12)) {
    case 0: return 0;
    case 1: return 1;
    case 2: return 0xFFFFFFFFu;
    case 3: return q->total;
    case 4: return q->total - 1;
    case 5: return q->data_start;
    case 6: return q->bbm_start + below(g, 8);
    case 7: return 1u << below(g, 32);
    case 8: return below(g, 512);
    case 9: return rnd(g);
    default: return q->data_start + below(g, q->total - q->data_start);
    }
}

static void fix_crc(struct ramdev *d, uint32_t blk, uint32_t len, uint32_t at)
{
    uint8_t b[BSIZE];
    uint32_t i;
    memcpy(b, d->mem + (size_t)blk * BSIZE, BSIZE);
    if (at < len)
        put32(b + at, 0);
    put32(b + at, n2_crc(crc_table, b, len));
    for (i = 0; i < 8; i++)
        ram_poke(d, blk * 8 + i, b + i * 512);
}

/* A block holding live metadata: follow a random inode. */
static uint32_t meta_block(struct ramdev *d, struct rng *g, const struct geometry *q)
{
    uint32_t t, i, m, k;
    for (t = 0; t < 30; t++) {
        i = below(g, q->inodes < 80 ? q->inodes : 80);
        k = q->itab_start + i / 32;
        m = peek32(d, k, i % 32 * 128 + 64 + 4 * (below(g, 2) ? 0 : 14 + below(g, 2)));
        if (m >= q->data_start && m < q->total)
            return m;
    }
    return q->itab_start;
}

static void mutate(struct ramdev *d, struct rng *g, const struct geometry *q)
{
    uint32_t n = 1 + below(g, below(g, 3) ? 3 : 30), blk, off, i;
    uint8_t s[512];
    while (n--) {
        switch (below(g, 11)) {
        case 0:                    /* bit flip anywhere */
            blk = below(g, q->total);
            goto flip;
        case 1:                    /* bit flip in the fixed metadata */
            blk = below(g, q->data_start);
            goto flip;
        case 2:                    /* in live directories and indirect blocks */
            blk = meta_block(d, g, q);
        flip:
            i = below(g, 8);
            off = below(g, 512);
            memcpy(s, d->mem + ((size_t)blk * 8 + i) * 512, 512);
            s[off] ^= (uint8_t)(1u << below(g, 8));
            ram_poke(d, blk * 8 + i, s);
            break;
        case 3: case 4:            /* inode field */
            i = below(g, q->inodes < 80 ? q->inodes : 80);
            poke32(d, q->itab_start + i / 32, i % 32 * 128 + 4 * below(g, 32), interesting(g, q));
            break;
        case 5:                    /* field of a live metadata block */
            blk = meta_block(d, g, q);
            poke32(d, blk, 4 * (below(g, 2) ? below(g, 40) : below(g, 1024)), interesting(g, q));
            break;
        case 6:                    /* orphan block, bitmaps */
            if (below(g, 2))
                poke32(d, q->orphan, 4 * below(g, 8), interesting(g, q));
            else
                poke32(d, q->bbm_start + below(g, 2), 4 * below(g, 32), interesting(g, q));
            break;
        case 7:                    /* superblock with a good checksum */
            poke32(d, 0, 4 * below(g, 20), interesting(g, q));
            fix_crc(d, 0, 508, 508);
            break;
        case 8:                    /* journal header with a good checksum */
            poke32(d, q->j_start, 4 * below(g, 6), interesting(g, q));
            fix_crc(d, q->j_start, 508, 508);
            break;
        case 9:                    /* descriptor with a good checksum */
            blk = q->j_start + 1;
            for (i = below(g, 4); i-- && peek32(d, blk, 0) == MAGIC_JDESC; )
                if (blk + 1 + peek32(d, blk, 4) < q->bbm_start)
                    blk += 1 + peek32(d, blk, 4);
            poke32(d, blk, 4 * below(g, 24), interesting(g, q));
            fix_crc(d, blk, BSIZE, 28);
            break;
        default:                   /* copy a sector over another */
            i = meta_block(d, g, q) * 8 + below(g, 8);
            memcpy(s, d->mem + (size_t)i * 512, 512);
            ram_poke(d, (below(g, 2) ? meta_block(d, g, q) : below(g, q->data_start)) * 8 + below(g, 8), s);
        }
    }
}

static int fine(long r, int clean)
{
    nops++;
    if (r >= 0)
        return 1;
    CHECK(r > -4096);
    if (r == -N2D_EIO) {
        neio++;
        if (clean)
            DIE("I/O error on an image that fsck calls clean");
    }
    return 0;
}

static void use(struct n2fs *fs, struct rng *g, int clean)
{
    static uint8_t buf[70000];
    struct n2fs_dirent e, last;
    struct n2fs_attr a;
    struct n2fs_statfs sf;
    uint32_t cookie, before, ino, dir, dir2, held = 0;
    char nn[300];
    size_t nl;
    int i, n;

    n2fs_statfs(fs, &sf);
    for (i = 0; i < 60; i++) {
        dir = below(g, 3) ? 1 + below(g, 60) : below(g, 6) ? 1 : interesting(g, (const struct geometry *)&fs->g);
        dir2 = below(g, 2) ? dir : 1 + below(g, 60);
        ino = 1 + below(g, 60);
        fine(n2fs_getattr(fs, ino, &a), clean);
        /* A random entry of the directory; the scan must advance and end. */
        cookie = 0;
        memset(&last, 0, sizeof last);
        n = (int)below(g, 40);
        for (;;) {
            before = cookie;
            if (n2fs_readdir(fs, dir, &cookie, &e) != 1)
                break;
            CHECK(cookie > before);
            if (n-- >= 0)
                last = e;
        }
        nl = (size_t)sprintf(nn, "n%u", below(g, 20));
        if (!below(g, 4)) {
            nl = 1 + below(g, 255);
            memset(nn, 'q', nl);
        }
        switch (below(g, 16)) {
        case 0: fine(n2fs_read(fs, ino, below(g, 100000), buf, sizeof buf), clean); break;
        case 1: fine(n2fs_write(fs, ino, below(g, 5000000), buf, below(g, sizeof buf)), clean); break;
        case 2: fine(n2fs_truncate(fs, ino, below(g, 3) ? below(g, 100000) : 0), clean); break;
        case 3: fine(n2fs_readlink(fs, ino, (char *)buf, sizeof buf), clean); break;
        case 4: fine(n2fs_create(fs, dir, nn, nl, 0644, 0, 0, 0, &ino), clean); break;
        case 5: fine(n2fs_mkdir(fs, dir, nn, nl, 0755, 0, 0, &ino), clean); break;
        case 6: fine(n2fs_symlink(fs, dir, nn, nl, (char *)memset(buf, 'z', 300), 1 + below(g, 300), 0, 0, &ino), clean); break;
        case 7: fine(n2fs_link(fs, ino, dir, nn, nl), clean); break;
        case 8: case 9: fine(n2fs_unlink(fs, dir, last.name, last.namelen), clean); break;
        case 10: fine(n2fs_rmdir(fs, dir, last.name, last.namelen), clean); break;
        case 11: case 12: fine(n2fs_rename(fs, dir, last.name, last.namelen, dir2, nn, nl), clean); break;
        case 13: fine(n2fs_sync(fs), clean); break;
        case 14:
            a.mode = rnd(g);
            a.uid = rnd(g);
            a.gid = rnd(g);
            a.atime = a.mtime = a.ctime = (int64_t)((uint64_t)rnd(g) << 32 | rnd(g));
            fine(n2fs_setattr(fs, ino, &a, rnd(g)), clean);
            break;
        default:
            if (held) {
                fine(n2fs_release(fs, held), clean);
                held = 0;
            } else if (n2fs_hold(fs, ino) == 0) {
                held = ino;
            }
        }
    }
    if (held)
        fine(n2fs_release(fs, held), clean);
}

int main(int argc, char **argv)
{
    uint64_t seed = 1;
    unsigned long nimg = 2000, k, i;
    long secs = 0;
    time_t start = time(0);
    struct world w;
    struct rng g;
    struct geometry q;
    struct n2fs_port port;
    struct n2fs_mount_opts mo;
    struct n2fs *fs;
    const struct profile *p;
    char why[200];
    int r, a;

    for (a = 1; a + 1 < argc; a += 2) {
        switch (argv[a][0] == '-' ? argv[a][1] : 0) {
        case 's': seed = strtoull(argv[a + 1], 0, 0); break;
        case 'n': nimg = strtoul(argv[a + 1], 0, 0); break;
        case 't': secs = atol(argv[a + 1]); break;
        default: fprintf(stderr, "bad option %s\n", argv[a]); return 2;
        }
    }
    n2_crc_init(crc_table);
    memset(&w, 0, sizeof w);
    for (k = 0; secs ? time(0) - start < secs : k < nimg; k++) {
        g.s = seed * 1000003 + k;
        if (k % 200 == 0) {        /* a new base image, usually with transactions in the log */
            uint64_t s = seed + k / 200;
            snprintf(die_context, sizeof die_context, "%s -s %llu (building base image %lu)", argv[0],
                     (unsigned long long)seed, k / 200);
            p = &profiles[s % 3];
            w_init(&w, p, s);
            for (i = 0; i < 300 + 300 * (s % 2); i++)
                w_step(&w);
            CHECK_EQ(n2fs_sync(w.fs), 0);
            q = w.fs->g;
            /* Forget the instance without unmounting: as after a power cut. */
            w.fs->ro = 1;
            CHECK_EQ(n2fs_unmount(w.fs), 0);
            w.dev.undoing = 1;
        }
        snprintf(die_context, sizeof die_context, "%s -s %llu -n %lu (image %lu)", argv[0], (unsigned long long)seed, k + 1, k);
        alarm(30);
        mutate(&w.dev, &g, &q);
        ram_port(&w.dev, &port);
        if (!below(&g, 30))
            port.sectors = below(&g, port.sectors + 1);
        port.write = 0;
        port.flush = 0;
        r = n2fs_check(&port, 1, 0, 0, 0);
        CHECK(r >= 0);
        if (r)
            ncheck_bad++;
        else
            ncheck_clean++;
        CHECK_EQ(w.dev.allocs, 0);
        if (!r && icheck(w.dev.mem, port.sectors, why, sizeof why))
            DIE("fsck calls it clean, icheck does not: %s", why);
        a = port.sectors == w.dev.sectors;
        ram_port(&w.dev, &port);
        if (a) {
            memset(&mo, 0, sizeof mo);
            mo.flags = below(&g, 6) ? 0 : N2FS_MOUNT_RDONLY;
            a = n2fs_mount(&port, &mo, &fs);
            if (a == 0) {
                nmount_ok++;
                use(fs, &g, r == 0);
                a = n2fs_unmount(fs);
                if (r == 0) {
                    CHECK_EQ(a, 0);
                    a = check_image(&w.dev, 0, 0);
                    if (a)
                        DIE("clean image became inconsistent: %d problems", a);
                }
            } else {
                nmount_bad++;
                if (r == 0)
                    DIE("fsck says clean, mount says %d", a);
            }
            CHECK_EQ(w.dev.allocs, 0);
        }
        ram_undo(&w.dev, 0);
        if (k % 200 == 199) {
            w_free(&w);
            memset(&w, 0, sizeof w);
        }
    }
    if (w.dev.mem)
        w_free(&w);
    printf("fuzz: %lu corrupted images (fsck: %lu bad, %lu still clean; mount: %lu ok, %lu refused), "
           "%lu operations on them, %lu EIO: no crash\n", k, ncheck_bad, ncheck_clean, nmount_ok, nmount_bad, nops, neio);
    return 0;
}
