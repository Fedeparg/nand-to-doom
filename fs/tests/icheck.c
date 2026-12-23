/* See icheck.h. Host only. Section numbers are those of docs/contracts/FS.md. */
#include "icheck.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define B 4096u

static uint8_t *im;                /* the image after replay */
static uint32_t total, jblocks, bbm, nbbm, ibm, nibm, itab, nitab, inodes, orphan_block, data;
static uint8_t *owned;             /* blocks reached */
static uint32_t *names, *subdirs, *parent_of;
static uint8_t *listed;            /* in the orphan block */
static int bad;
static char *text;
static size_t textlen;

static void complain(const char *fmt, ...)
{
    va_list ap;
    if (!bad++ && textlen) {
        va_start(ap, fmt);
        vsnprintf(text, textlen, fmt, ap);
        va_end(ap);
    }
}

static uint32_t u16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }
static uint64_t u64(const uint8_t *p) { return u32(p) | (uint64_t)u32(p + 4) << 32; }
static uint8_t *block(uint32_t n) { return im + (size_t)n * B; }

static uint32_t crc(const uint8_t *p, size_t n)
{
    static uint32_t table[256];
    uint32_t c, i;
    int k;
    if (!table[1])
        for (i = 0; i < 256; i++) {
            for (c = i, k = 0; k < 8; k++)
                c = c & 1 ? c >> 1 ^ 0xEDB88320u : c >> 1;
            table[i] = c;
        }
    for (c = 0xFFFFFFFFu; n--; p++)
        c = table[(c ^ *p) & 255] ^ c >> 8;
    return ~c;
}

/* ---- section 1: superblock ---- */

static int super_ok(const uint8_t *s, uint32_t region)
{
    uint32_t at = 1;

    if (memcmp(s, "N2FSv1\0\0", 8) || u32(s + 508) != crc(s, 508) || u32(s + 8) != B)
        return 0;
    total = u32(s + 12);
    jblocks = u32(s + 20);
    nitab = u32(s + 44);
    if (total < 128 || total > 1u << 24 || total > region || jblocks < 2 || jblocks > total || !nitab || nitab > total)
        return 0;
    inodes = 32 * nitab;
    nbbm = (total + 8 * B - 1) / (8 * B);
    nibm = (inodes + 8 * B - 1) / (8 * B);
    if (u32(s + 16) != at) return 0;
    at += jblocks;
    if (u32(s + 24) != at || u32(s + 28) != nbbm) return 0;
    bbm = at;
    at += nbbm;
    if (u32(s + 32) != at || u32(s + 36) != nibm) return 0;
    ibm = at;
    at += nibm;
    if (u32(s + 40) != at) return 0;
    itab = at;
    at += nitab;
    if (u32(s + 48) != inodes || u32(s + 52) != at) return 0;
    orphan_block = at;
    data = at + 1;
    return u32(s + 56) == data && data < total - 1;
}

/* ---- section 2: replay ---- */

static void replay(uint64_t fs_id)
{
    const uint8_t *h = block(1);
    uint8_t *before = malloc((size_t)jblocks * B);
    uint32_t at = 1, d, i, n, nd;
    uint64_t seq;

    memcpy(before, h, (size_t)jblocks * B);
    seq = u64(h + 8);
    if (u32(h) != 0x484A324Eu || u32(h + 508) != crc(h, 508) || u64(h + 16) != fs_id) {
        complain("journal header damaged");
        seq = u64(before + B + 8);      /* the log says itself where it starts, if it holds anything */
    }
    for (;; seq++) {
        const uint8_t *first = before + (size_t)at * B;
        if (at >= jblocks)
            break;
        n = u32(first + 4);
        nd = n / 508 + (n % 508 != 0);
        if (!n || n >= jblocks || at + nd + n > jblocks) {
            uint8_t copy[B];
            memcpy(copy, first, B);
            memset(copy + 28, 0, 4);
            if (u32(copy) == 0x444A324Eu && u64(copy + 8) == seq && u64(copy + 16) == fs_id && !u32(copy + 24) &&
                u32(first + 28) == crc(copy, B))
                complain("transaction %llu has %u blocks", (unsigned long long)seq, n);
            break;
        }
        for (d = 0; d < nd; d++) {
            uint8_t copy[B];
            memcpy(copy, first + (size_t)d * B, B);
            memset(copy + 28, 0, 4);
            if (u32(copy) != 0x444A324Eu || u32(copy + 4) != n || u64(copy + 8) != seq || u64(copy + 16) != fs_id ||
                u32(copy + 24) != d || u32(first + (size_t)d * B + 28) != crc(copy, B))
                break;
        }
        if (d < nd)
            break;
        for (i = 0; i < n; i++) {
            const uint8_t *e = first + (size_t)(i / 508) * B + 32 + 8 * (i % 508);
            if (u32(e + 4) != crc(first + (size_t)(nd + i) * B, B))
                break;
        }
        if (i < n)
            break;
        for (i = 0; i < n; i++) {
            uint32_t home = u32(first + (size_t)(i / 508) * B + 32 + 8 * (i % 508));
            if (home < bbm || home >= total - 1)
                complain("transaction %llu writes block %u", (unsigned long long)seq, home);
            else
                memcpy(block(home), first + (size_t)(nd + i) * B, B);
        }
        at += nd + n;
    }
    free(before);
}

/* ---- inodes ---- */

static int claim(uint32_t b, uint32_t ino)
{
    if (b < data || b >= total - 1) {
        complain("inode %u: block %u is outside the data area", ino, b);
        return 0;
    }
    if (owned[b]) {
        complain("inode %u: block %u has two owners", ino, b);
        return 0;
    }
    owned[b] = 1;
    return 1;
}

struct map { uint32_t *at; uint64_t blocks; uint32_t used; };

/* Reads the pointers below `b` (levels of indirection) into the flat map. */
static void walk(struct map *m, uint32_t ino, uint32_t b, int level, uint64_t index)
{
    uint64_t span = level == 2 ? 1024 : 1;
    uint32_t i, any = 0;

    if (!b)
        return;
    if (!claim(b, ino))
        return;
    m->used++;
    if (!level) {
        if (index >= m->blocks)
            complain("inode %u: block %u is mapped beyond the end", ino, b);
        else
            m->at[index] = b;
        return;
    }
    for (i = 0; i < 1024; i++) {
        uint32_t p = u32(block(b) + 4 * i);
        any |= p;
        walk(m, ino, p, level - 1, index + i * span);
    }
    if (!any)
        complain("inode %u: indirect block %u is empty", ino, b);
}

static uint32_t type_of(uint32_t mode) { return mode >> 12; }

static const uint8_t *inode(uint32_t n) { return block(itab + n / 32) + n % 32 * 128; }

static void directory(uint32_t ino, const struct map *m)
{
    struct { const uint8_t *name; uint32_t len; } *all;
    uint32_t b, i, k, count = 0;

    all = malloc((size_t)(m->blocks * 341 + 1) * sizeof *all);
    for (b = 0; b < m->blocks; b++) {
        const uint8_t *p;
        uint8_t used[B];
        uint32_t slots, live = 0, sum = 0, heap;

        if (!m->at[b]) {
            complain("directory %u: hole at block %u", ino, b);
            continue;
        }
        p = block(m->at[b]);
        slots = u16(p + 4);
        heap = u16(p + 8);
        if (u32(p) != 0x4244324Eu || u32(p + 12) || 16 + 12 * slots > B || heap < 16 + 12 * slots || heap > B) {
            complain("directory %u: bad header in block %u", ino, b);
            continue;
        }
        memset(used, 0, sizeof used);
        for (i = 0; i < slots; i++) {
            const uint8_t *s = p + 16 + 12 * i;
            uint32_t child = u32(s), off = u16(s + 8), len = s[10], hash = 2166136261u;

            if (!child)
                continue;
            live++;
            sum += len;
            if (!len || off < heap || off + len > B) {
                complain("directory %u: slot %u.%u has a bad name", ino, b, i);
                continue;
            }
            for (k = 0; k < len; k++) {
                if (!p[off + k] || p[off + k] == '/' || used[off + k])
                    complain("directory %u: slot %u.%u: byte %u of the name", ino, b, i, k);
                used[off + k] = 1;
                hash = (hash ^ p[off + k]) * 16777619u;
            }
            if (hash != u32(s + 4))
                complain("directory %u: slot %u.%u: wrong hash", ino, b, i);
            if ((len == 1 && p[off] == '.') || (len == 2 && p[off] == '.' && p[off + 1] == '.'))
                complain("directory %u: '.' or '..' is stored", ino);
            for (k = 0; k < count; k++)
                if (all[k].len == len && !memcmp(all[k].name, p + off, len))
                    complain("directory %u: slot %u.%u: duplicate name", ino, b, i);
            all[count].name = p + off;
            all[count++].len = len;
            if (child >= inodes || !u32(inode(child))) {
                complain("directory %u: slot %u.%u: inode %u is not in use", ino, b, i, child);
                continue;
            }
            if (s[11] != type_of(u32(inode(child))))
                complain("directory %u: slot %u.%u: type %u of inode %u", ino, b, i, s[11], child);
            names[child]++;
            if (type_of(u32(inode(child))) == 4) {
                subdirs[ino]++;
                parent_of[child] = ino;
                if (u32(inode(child) + 56) != ino)
                    complain("directory %u: its parent is not %u", child, ino);
            }
        }
        if (live != u16(p + 6) || sum != u16(p + 10))
            complain("directory %u: block %u: wrong counts", ino, b);
        if (!live && slots)
            complain("directory %u: block %u: empty, slots not reset", ino, b);
        if (!live && b + 1 == m->blocks)
            complain("directory %u: empty block at the end", ino);
    }
    free(all);
}

static void check_inode(uint32_t n)
{
    const uint8_t *p = inode(n);
    uint32_t mode = u32(p), type = type_of(mode), i;
    uint64_t size = u64(p + 16);
    struct map m;

    if (!mode) {
        for (i = 0; i < 128; i++)
            if (p[i] && (i < 52 || i >= 56)) {
                complain("free inode %u: byte %u is not zero", n, i);
                return;
            }
        return;
    }
    if (mode >> 16 || (type != 1 && type != 2 && type != 4 && type != 6 && type != 8 && type != 10 && type != 12)) {
        complain("inode %u: mode %o", n, mode);
        return;
    }
    if (u32(p + 60))
        complain("inode %u: reserved field", n);
    if (size > 0xFFFFF000u || (type == 4 && size % B) || (type == 10 && (!size || size >= B)) ||
        (type != 4 && type != 8 && type != 10 && size)) {
        complain("inode %u: size %llu", n, (unsigned long long)size);
        return;
    }
    if (type == 10 && size <= 64) {
        if (u32(p + 48))
            complain("inode %u: short symlink with blocks", n);
        return;
    }
    memset(&m, 0, sizeof m);
    m.blocks = (size + B - 1) / B;
    m.at = calloc((size_t)m.blocks + 1, sizeof *m.at);
    for (i = 0; i < 14; i++)
        walk(&m, n, u32(p + 64 + 4 * i), 0, i);
    walk(&m, n, u32(p + 64 + 56), 1, 14);
    walk(&m, n, u32(p + 64 + 60), 2, 14 + 1024);
    if (m.used != u32(p + 48))
        complain("inode %u: %u blocks, %u in the inode", n, m.used, u32(p + 48));
    if (type == 10 && !m.at[0])
        complain("inode %u: symlink without its block", n);
    if (type == 4)
        directory(n, &m);
    free(m.at);
}

static int bit(uint32_t area, uint32_t n) { return block(area + n / (8 * B))[n % (8 * B) / 8] >> n % 8 & 1; }

int icheck(const uint8_t *image, uint32_t sectors, char *msg, size_t msglen)
{
    uint32_t region = sectors / 8, i, k;
    size_t bytes = (size_t)region * B;
    int first, last;

    bad = 0;
    text = msg;
    textlen = msglen;
    if (msglen)
        *msg = 0;
    if (region < 128)
        return 1;
    im = malloc(bytes);
    memcpy(im, image, bytes);
    first = super_ok(im, region);
    /* the backup is at the end of the file system, which without the first
     * superblock can only be taken to be the end of the region */
    if (first) {
        last = !memcmp(block(0), block(total - 1), 512);
    } else {
        last = super_ok(block(region - 1), region) && total == region;
        if (last)
            memcpy(im, block(region - 1), B);
    }
    if (!first || !last)
        complain("superblock: %s copy damaged", first ? "second" : last ? "first" : "every");
    if (!first && !last) {
        free(im);
        return bad;
    }
    replay(u64(im + 60));
    owned = calloc(total, 1);
    listed = calloc(inodes, 1);
    names = calloc(inodes, sizeof *names);
    subdirs = calloc(inodes, sizeof *subdirs);
    parent_of = calloc(inodes, sizeof *parent_of);

    if (u32(block(orphan_block)) != 0x524F324Eu)
        complain("orphan block: magic");
    for (i = 1; i < 1024; i++) {
        uint32_t n = u32(block(orphan_block) + 4 * i);
        if (!n)
            continue;
        if (n >= inodes || listed[n] || !u32(inode(n)) || u32(inode(n) + 4))
            complain("orphan block: entry %u is inode %u", i, n);
        else
            listed[n] = 1;
    }
    for (i = 0; i < inodes; i++)
        check_inode(i);
    if (type_of(u32(inode(1))) != 4 || u32(inode(1) + 56) != 1 || names[1])
        complain("root directory");
    for (i = 0; i < 128; i++)
        if (inode(0)[i]) {
            complain("inode 0 is not empty");
            break;
        }
    for (i = 1; i < inodes; i++) {
        uint32_t mode = u32(inode(i)), nlink = u32(inode(i) + 4), at = i;
        int is_dir = type_of(mode) == 4;
        if (!!mode != bit(ibm, i))
            complain("inode bitmap: inode %u", i);
        if (!mode)
            continue;
        if (listed[i]) {
            if (names[i] || subdirs[i])
                complain("inode %u is an orphan and in use", i);
            continue;
        }
        if (!is_dir ? nlink != names[i] || !nlink : nlink != 2 + subdirs[i] || (i != 1 && names[i] != 1))
            complain("inode %u: nlink %u, %u names, %u subdirectories", i, nlink, names[i], subdirs[i]);
        for (k = 0; is_dir && at != 1 && at && k <= inodes; k++)
            at = parent_of[at];
        if (is_dir && at != 1)
            complain("directory %u is not below the root", i);
    }
    if (!bit(ibm, 0))
        complain("inode bitmap: bit 0");
    for (i = inodes; i < nibm * 8 * B; i++)
        if (!bit(ibm, i)) {
            complain("inode bitmap: bit %u beyond the end", i);
            break;
        }
    for (i = 0; i < nbbm * 8 * B; i++) {
        int want = i < data || i >= total - 1 || owned[i];
        if (bit(bbm, i) != want)
            complain("block bitmap: block %u is %s", i, want ? "in use but free" : "leaked");
    }
    free(im);
    free(owned);
    free(listed);
    free(names);
    free(subdirs);
    free(parent_of);
    return bad;
}
