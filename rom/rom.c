/* Boot loader: sector 0 -> kernel ELF -> PT_LOAD segments -> entry point.
 * Whatever is wrong with the disk, the answer is N2D_RAM_BASE, where a test
 * harness may have put an image. */
#include <n2d/defs.h>

typedef unsigned char u8;
typedef unsigned int u32;

unsigned int rom_load(void);

static u32 rd(u32 a) { return *(volatile u32 *)a; }
static void wr(u32 a, u32 v) { *(volatile u32 *)a = v; }

static void puts_uart(const char *s)
{
    while (*s) *(volatile u8 *)N2D_UART_BASE = (u8)*s++;
}

/* The disk as seen through the device's sector buffer. */
struct disk {
    u32 base;                   /* byte offset on the disk of the file being read */
    u32 sector;                 /* sector in the device buffer */
    int failed;
};

static void seek(struct disk *d, u32 sector)
{
    if (sector == d->sector) return;
    wr(N2D_BLK_BASE + N2D_BLK_SECTOR, sector);
    wr(N2D_BLK_BASE + N2D_BLK_CMD, N2D_BLK_CMD_READ);
    if (rd(N2D_BLK_BASE + N2D_BLK_STATUS) & N2D_BLK_STATUS_ERROR) d->failed = 1;
    d->sector = sector;
}

/* The word at a 4-byte aligned offset in the file. */
static u32 word(struct disk *d, u32 off)
{
    off += d->base;
    seek(d, off / N2D_SECTOR_SIZE);
    return rd(N2D_BLK_BASE + N2D_BLK_BUFFER + off % N2D_SECTOR_SIZE);
}

static u8 byte(struct disk *d, u32 off) { return (u8)(word(d, off & ~3u) >> (8 * (off & 3))); }

/* ELF32: e_ident 0, e_type/e_machine 16, e_entry 24, e_phoff 28,
 * e_phentsize/e_phnum 42/44. Program header: type 0, offset 4, vaddr 8,
 * paddr 12, filesz 16, memsz 20. */

/* Checks the program header at h, or loads its segment. The segment must end by
 * limit: the 64 KiB above it hold our stack. */
static int segment(struct disk *d, u32 h, u32 bytes, u32 limit, int load)
{
    u32 off = word(d, h + 4), pa = word(d, h + 12), filesz = word(d, h + 16), memsz = word(d, h + 20), k = 0;
    if (word(d, h) != 1 || memsz == 0) return 1;
    /* GNU ld makes a segment of just the ELF headers below the first page. */
    if (pa < N2D_RAM_BASE) return 1;
    if (filesz > memsz || pa >= limit || memsz > limit - pa || off > bytes || filesz > bytes - off) return 0;
    if (!load) return 1;
    if (((off | pa) & 3) == 0)
        for (; k + 4 <= filesz; k += 4) *(u32 *)(pa + k) = word(d, off + k);
    for (; k < filesz; k++) *(u8 *)(pa + k) = byte(d, off + k);
    for (; k < memsz && ((pa + k) & 3); k++) *(u8 *)(pa + k) = 0;
    for (; k + 4 <= memsz; k += 4) *(u32 *)(pa + k) = 0;
    for (; k < memsz; k++) *(u8 *)(pa + k) = 0;
    return 1;
}

unsigned int rom_load(void)
{
    struct disk d;
    u32 bytes, entry, phoff, phnum, i, ram_end = N2D_RAM_BASE + rd(N2D_SYSINFO_BASE + N2D_SYSINFO_RAM_SIZE);

    d.base = 0;
    d.sector = 0xffffffffu;
    d.failed = 0;
    if (rd(N2D_BLK_BASE + N2D_BLK_CAPACITY) == 0) return N2D_RAM_BASE;
    if (word(&d, 0) != 0x4444324eu || word(&d, 4) != 0x314b5349u) {     /* "N2DDISK1" */
        puts_uart("rom: no boot header\n");
        return N2D_RAM_BASE;
    }
    i = word(&d, 8);
    bytes = word(&d, 12);
    if (d.failed || bytes < 52 || i >= 0x800000u) goto bad;
    d.base = i * N2D_SECTOR_SIZE;
    if (word(&d, 0) != 0x464c457fu || (word(&d, 4) & 0xffff) != 0x0101 || word(&d, 16) != 0x00f30002u) goto bad;
    entry = word(&d, 24);
    phoff = word(&d, 28);
    phnum = word(&d, 44) & 0xffff;
    if ((phoff & 3) || (word(&d, 40) >> 16) != 32) goto bad;
    if ((entry & 3) || entry < N2D_RAM_BASE || entry >= ram_end) goto bad;

    /* Check everything first: the fallback is a kernel already in memory. */
    for (i = 0; i < phnum; i++)
        if (!segment(&d, phoff + i * 32, bytes, ram_end - 0x10000, 0)) goto bad;
    if (d.failed) goto bad;
    for (i = 0; i < phnum; i++) segment(&d, phoff + i * 32, bytes, ram_end - 0x10000, 1);
    if (d.failed) goto bad;
    return entry;
bad:
    puts_uart("rom: bad kernel image\n");
    return N2D_RAM_BASE;
}
