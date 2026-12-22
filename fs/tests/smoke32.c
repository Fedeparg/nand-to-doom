/* The same fixed workload on the 32-bit target and on the host: both must print
 * the same line (checksums of all results and of the final image).
 * Freestanding on riscv32 (run by qemu-riscv32 or the emulator's user mode);
 * with -DHOST an ordinary program. */
#include "../n2fs_int.h"

#define SECTORS 6000u
static uint8_t disk[SECTORS * 512];
static uint32_t heap[1200000];     /* bytes / 4 */
static uint32_t heap_top, live;
static uint32_t crc_table[CRC_TABLE];

#ifdef HOST
#include <stdio.h>
static void out(const char *s) { fputs(s, stdout); }
#else
long sys3(long a, long b, long c, long nr);
int smoke_main(void);
static void out(const char *s)
{
    long n = 0;
    while (s[n])
        n++;
    sys3(1, (long)s, n, 64);
}
void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *a = d;
    const unsigned char *b = s;
    while (n--)
        *a++ = *b++;
    return d;
}
void *memset(void *d, int c, size_t n)
{
    unsigned char *a = d;
    while (n--)
        *a++ = (unsigned char)c;
    return d;
}
int memcmp(const void *x, const void *y, size_t n)
{
    const unsigned char *a = x, *b = y;
    for (; n--; a++, b++)
        if (*a != *b)
            return *a - *b;
    return 0;
}
#endif

static int rd(void *c, uint32_t s, uint32_t n, void *b)
{
    (void)c;
    if (s + n > SECTORS)
        return -1;
    memcpy(b, disk + s * 512, n * 512);
    return 0;
}
static int wr(void *c, uint32_t s, uint32_t n, const void *b)
{
    (void)c;
    if (s + n > SECTORS)
        return -1;
    memcpy(disk + s * 512, b, n * 512);
    return 0;
}
static int fl(void *c) { (void)c; return 0; }
static void *al(void *c, size_t n)
{
    uint32_t *p = &heap[heap_top];
    (void)c;
    n = (n + 15) / 16 * 4;
    if (n > sizeof heap / 4 - heap_top)
        return 0;
    heap_top += (uint32_t)n;
    live++;
    return p;
}
static void fr(void *c, void *p)   /* a stack of instances: reset when empty */
{
    (void)c;
    (void)p;
    if (--live == 0)
        heap_top = 0;
}
static int64_t tick;
static int64_t nw(void *c) { (void)c; return tick++ * 1000000007; }

static uint32_t seed = 12345;
static uint32_t rnd(uint32_t n)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}

static void hex(uint32_t v)
{
    char s[10];
    int i;
    for (i = 0; i < 8; i++)
        s[i] = "0123456789abcdef"[v >> (28 - 4 * i) & 15];
    s[8] = ' ';
    s[9] = 0;
    out(s);
}

int smoke_main(void)
{
    static uint8_t buf[70000];
    struct n2fs_port port;
    struct n2fs_dirent e;
    struct n2fs_attr a;
    struct n2fs *fs;
    uint32_t dirs[8], i, k, sum = 0, ino, cookie, d, d2;
    uint8_t rec[4];
    char n1[8], n2[8];
    int32_t r;

    memset(&port, 0, sizeof port);
    port.sectors = SECTORS;
    port.read = rd;
    port.write = wr;
    port.flush = fl;
    port.alloc = al;
    port.free = fr;
    port.now = nw;
    n2_crc_init(crc_table);
    if (n2fs_format(&port, 0) || n2fs_mount(&port, 0, &fs)) {
        out("mount failed\n");
        return 1;
    }
    for (i = 0; i < 8; i++)
        dirs[i] = N2FS_ROOT_INO;
    for (i = 0; i < 20000; i++) {
        d = dirs[rnd(8)];
        d2 = dirs[rnd(8)];
        memcpy(n1, "name\xC3\x00\x00", 8);
        memcpy(n2, "name\xC3\x00\x00", 8);
        n1[5] = (char)(200 + rnd(20));
        n2[5] = (char)(200 + rnd(20));
        ino = 1 + rnd(60);
        cookie = 0;
        switch (rnd(11)) {
        case 0: r = n2fs_create(fs, d, n1, 6, 0644, 1, 2, 0, &k); break;
        case 1:
            r = n2fs_mkdir(fs, d, n1, 6, 0755, 1, 2, &k);
            if (!r)
                dirs[rnd(8)] = k;
            break;
        case 2: r = n2fs_unlink(fs, d, n1, 6); break;
        case 3: r = n2fs_rmdir(fs, d, n1, 6); break;
        case 4: r = n2fs_rename(fs, d, n1, 6, d2, n2, 6); break;
        case 5: r = n2fs_link(fs, ino, d, n1, 6); break;
        case 6: case 7:
            k = 1 + rnd(9000);
            memset(buf, (int)(i & 255), k);
            r = n2fs_write(fs, ino, rnd(4) ? rnd(100000) : rnd(0xFFF00000u), buf, k);
            break;
        case 8: r = n2fs_truncate(fs, ino, rnd(2) ? rnd(50000) : 0); break;
        case 9:
            r = n2fs_read(fs, ino, rnd(60000), buf, sizeof buf);
            if (r > 0)
                sum ^= n2_crc(crc_table, buf, (size_t)r);
            break;
        default:
            r = n2fs_getattr(fs, ino, &a);
            if (!r)
                sum += (uint32_t)a.size + (uint32_t)(a.mtime >> 3) + a.blocks;
            while (n2fs_readdir(fs, d, &cookie, &e) == 1)
                sum = sum * 31 + e.ino + cookie;
        }
        put32(rec, (uint32_t)r);
        sum = sum * 33 + n2_crc(crc_table, rec, 4);
        if (i % 1000 == 999) {
            r = n2fs_unmount(fs);
            r = r ? r : n2fs_check(&port, 0, 0, 0, 0);
            if (r || n2fs_mount(&port, 0, &fs)) {
                out("inconsistent\n");
                return 1;
            }
        }
    }
    r = n2fs_unmount(fs);
    hex(sum);
    hex(n2_crc(crc_table, disk, sizeof disk));
    out(r ? "FAILED\n" : "ok\n");
    return r != 0;
}

#ifdef HOST
int main(void) { return smoke_main(); }
#endif
