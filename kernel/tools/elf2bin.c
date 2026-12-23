/* elf2bin: flatten the PT_LOAD segments of an ELF32 little-endian file.
 *   elf2bin BASE LIMIT IN.elf OUT.bin
 * Byte 0 of the output is address BASE. Segments that end below BASE are
 * skipped, anything beyond BASE+LIMIT is an error. Segments with
 * .bss are refused: a ROM has no writable memory. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char *in;
static size_t in_len;

static uint32_t w32(size_t at)
{
    if (at + 4 > in_len) {
        fprintf(stderr, "elf2bin: truncated file\n");
        exit(1);
    }
    return in[at] | ((uint32_t)in[at + 1] << 8) | ((uint32_t)in[at + 2] << 16) | ((uint32_t)in[at + 3] << 24);
}

int main(int argc, char **argv)
{
    uint32_t base, limit, i, end = 0;
    unsigned char *out;
    FILE *f;

    if (argc != 5) {
        fprintf(stderr, "usage: elf2bin BASE LIMIT IN.elf OUT.bin\n");
        return 2;
    }
    base = (uint32_t)strtoul(argv[1], NULL, 0);
    limit = (uint32_t)strtoul(argv[2], NULL, 0);
    f = fopen(argv[3], "rb");
    in = malloc(16u << 20);
    out = calloc(limit ? limit : 1, 1);
    if (!f || !in || !out) {
        fprintf(stderr, "elf2bin: cannot read %s\n", argv[3]);
        return 1;
    }
    in_len = fread(in, 1, 16u << 20, f);
    fclose(f);
    if (w32(0) != 0x464c457fu || in[4] != 1 || in[5] != 1) {
        fprintf(stderr, "elf2bin: %s is not a 32-bit little-endian ELF file\n", argv[3]);
        return 1;
    }
    if (w32(24) != base) {
        fprintf(stderr, "elf2bin: entry point 0x%lx is not the base\n", (unsigned long)w32(24));
        return 1;
    }
    for (i = 0; i < (w32(44) & 0xffff); i++) {
        size_t h = w32(28) + (size_t)i * 32;
        uint32_t off = w32(h + 4), pa = w32(h + 12), fsz = w32(h + 16), msz = w32(h + 20);
        if (w32(h) != 1 || msz == 0 || pa + msz <= base) continue;
        if (pa < base || msz != fsz || pa - base > limit || msz > limit - (pa - base) || off + (size_t)fsz > in_len) {
            fprintf(stderr, "elf2bin: segment at 0x%lx does not fit (or has .bss)\n", (unsigned long)pa);
            return 1;
        }
        memcpy(out + (pa - base), in + off, fsz);
        if (pa - base + fsz > end) end = pa - base + fsz;
    }
    f = fopen(argv[4], "wb");
    if (!f || fwrite(out, 1, end, f) != end || fclose(f)) {
        fprintf(stderr, "elf2bin: cannot write %s\n", argv[4]);
        return 1;
    }
    return 0;
}
