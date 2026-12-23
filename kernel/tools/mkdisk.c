/* mkdisk: write a disk image (docs/contracts/SOFTWARE.md section 6).
 *   mkdisk [-k KERNEL.elf] [-f FSIMAGE] [-s FS_MIB] -o OUT
 *   mkdisk -k KERNEL.elf -u DISK
 * Boot header, kernel ELF, and a file-system region that is empty (zeros) or
 * filled with FSIMAGE. The region is FS_MIB MiB (default 32), or the size of
 * FSIMAGE if that is larger. With -u, only replaces the kernel of an existing
 * disk (inside the system, /dev/disk0). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <n2d/defs.h>

static void die(const char *what, const char *arg)
{
    fprintf(stderr, "mkdisk: %s: %s\n", what, arg);
    exit(1);
}

static void put32(unsigned char *p, uint32_t v)
{
    int i;
    for (i = 0; i < 4; i++) p[i] = (unsigned char)(v >> (8 * i));
}

static uint32_t get32(const unsigned char *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Append a file to out; returns its size. */
static uint32_t copy_file(const char *name, FILE *out)
{
    static unsigned char b[65536];
    uint32_t total = 0;
    size_t n;
    FILE *f = fopen(name, "rb");
    if (!f) die("cannot open", name);
    while ((n = fread(b, 1, sizeof b, f)) > 0) {
        if (fwrite(b, 1, n, out) != n) die("write error", name);
        total += (uint32_t)n;
    }
    if (ferror(f)) die("cannot read", name);
    fclose(f);
    return total;
}

static uint32_t file_size(const char *name)
{
    FILE *f = fopen(name, "rb");
    long n;

    if (!f) die("cannot open", name);
    if (fseek(f, 0, SEEK_END) || (n = ftell(f)) < 0) die("seek", name);
    fclose(f);
    return (uint32_t)n;
}

/* The kernel is written first and the header, with its size, last. */
static int update(const char *kernel, const char *disk)
{
    unsigned char h[N2D_SECTOR_SIZE];
    uint32_t ksec, fsec, kbytes;
    FILE *f = fopen(disk, "r+b");

    if (!f) die("cannot open", disk);
    if (fread(h, 1, sizeof h, f) != sizeof h || memcmp(h, "N2DDISK1", 8)) die("not a disk image", disk);
    ksec = get32(h + 8);
    fsec = get32(h + 16);
    if (fsec <= ksec || file_size(kernel) > (uint64_t)(fsec - ksec) * N2D_SECTOR_SIZE)
        die("does not fit before the file system", kernel);
    if (fseek(f, (long)ksec * N2D_SECTOR_SIZE, SEEK_SET)) die("seek", disk);
    kbytes = copy_file(kernel, f);
    put32(h + 12, kbytes);
    if (fseek(f, 0, SEEK_SET) || fwrite(h, 1, sizeof h, f) != sizeof h) die("write error", disk);
    if (fclose(f)) die("write error", disk);
    return 0;
}

int main(int argc, char **argv)
{
    const char *kernel = NULL, *fs = NULL, *outname = NULL, *disk = NULL;
    unsigned char h[N2D_SECTOR_SIZE];
    uint32_t fs_mib = 32, kbytes = 0, fbytes = 0, sectors;
    FILE *out;
    int i;

    for (i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "-k")) kernel = argv[i + 1];
        else if (!strcmp(argv[i], "-f")) fs = argv[i + 1];
        else if (!strcmp(argv[i], "-s")) fs_mib = (uint32_t)strtoul(argv[i + 1], NULL, 0);
        else if (!strcmp(argv[i], "-o")) outname = argv[i + 1];
        else if (!strcmp(argv[i], "-u")) disk = argv[i + 1];
        else die("unknown option", argv[i]);
    }
    if (i == argc && disk && kernel && !outname && !fs) return update(kernel, disk);
    if (i != argc || !outname || disk)
        die("usage", "mkdisk [-k KERNEL.elf] [-f FSIMAGE] [-s FS_MIB] -o OUT | -k KERNEL.elf -u DISK");
    if (fs_mib > 2047) die("too large", "-s");
    out = fopen(outname, "wb");
    if (!out) die("cannot create", outname);

    if (fseek(out, (long)N2D_DISK_KERNEL_SECTOR_DEFAULT * N2D_SECTOR_SIZE, SEEK_SET)) die("seek", outname);
    if (kernel) kbytes = copy_file(kernel, out);
    if (kbytes > (uint32_t)(N2D_DISK_FS_SECTOR_DEFAULT - N2D_DISK_KERNEL_SECTOR_DEFAULT) * N2D_SECTOR_SIZE)
        die("does not fit before the file system", kernel);
    if (fseek(out, (long)N2D_DISK_FS_SECTOR_DEFAULT * N2D_SECTOR_SIZE, SEEK_SET)) die("seek", outname);
    if (fs) fbytes = copy_file(fs, out);
    sectors = fs_mib * 2048;
    if (fbytes > sectors * N2D_SECTOR_SIZE) sectors = (fbytes + N2D_SECTOR_SIZE - 1) / N2D_SECTOR_SIZE;
    if (sectors && (uint64_t)sectors * N2D_SECTOR_SIZE > fbytes) {      /* extend to the full size */
        if (fseek(out, (long)(N2D_DISK_FS_SECTOR_DEFAULT + sectors) * N2D_SECTOR_SIZE - 1, SEEK_SET) ||
            fputc(0, out) == EOF)
            die("cannot extend", outname);
    }

    memset(h, 0, sizeof h);
    memcpy(h, "N2DDISK1", 8);
    put32(h + 8, N2D_DISK_KERNEL_SECTOR_DEFAULT);
    put32(h + 12, kbytes);
    put32(h + 16, N2D_DISK_FS_SECTOR_DEFAULT);
    put32(h + 20, sectors);
    if (fseek(out, 0, SEEK_SET) || fwrite(h, 1, sizeof h, out) != sizeof h) die("write error", outname);
    if (fclose(out)) die("write error", outname);
    return 0;
}
