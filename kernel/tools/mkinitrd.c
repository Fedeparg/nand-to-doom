/* mkinitrd: pack files into the kernel's initial file tree (kernel/initrd.h).
 *
 *   mkinitrd [-s] -o OUT ENTRY...
 *     path=FILE     regular file, mode 0755 if the path starts with bin/, else 0644
 *     path/         directory
 *   -s: write assembly (a symbol initrd_data in .rodata) instead of raw bytes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MODE_DIR 0040755u
#define MODE_REG 0100000u

static unsigned char *out;
static size_t len, cap;

static void die(const char *what, const char *arg)
{
    fprintf(stderr, "mkinitrd: %s: %s\n", what, arg);
    exit(1);
}

static void put_bytes(const void *p, size_t n)
{
    if (len + n + 4 > cap) {
        cap = (len + n + 4) * 2;
        out = realloc(out, cap);
        if (!out) die("out of memory", "");
    }
    if (n) memcpy(out + len, p, n);
    len += n;
    while (len % 4) out[len++] = 0;
}

static void put_word(unsigned long v)
{
    unsigned char b[4];
    int i;
    for (i = 0; i < 4; i++) b[i] = (unsigned char)(v >> (8 * i));
    put_bytes(b, 4);
}

static void put_entry(const char *path, size_t n, unsigned long mode, const void *data, size_t size)
{
    put_word(mode);
    put_word((unsigned long)n);
    put_word((unsigned long)size);
    put_bytes(path, n);
    put_bytes(data, size);
}

static unsigned char *read_file(const char *name, size_t *size)
{
    FILE *f = fopen(name, "rb");
    unsigned char *b = NULL;
    size_t n = 0, c = 0, r;
    if (!f) die("cannot open", name);
    do {
        if (n == c) {
            c = c ? c * 2 : 65536;
            b = realloc(b, c);
            if (!b) die("out of memory", name);
        }
        r = fread(b + n, 1, c - n, f);
        n += r;
    } while (r > 0);
    if (ferror(f)) die("cannot read", name);
    fclose(f);
    *size = n;
    return b;
}

int main(int argc, char **argv)
{
    const char *outname = NULL;
    int i, as_text = 0;
    size_t k;
    FILE *f;

    put_bytes("N2DINIT1", 8);
    for (i = 1; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        size_t n = strlen(argv[i]);
        if (!strcmp(argv[i], "-s")) {
            as_text = 1;
        } else if (!strcmp(argv[i], "-o") && i + 1 < argc) {
            outname = argv[++i];
        } else if (eq) {
            size_t size;
            unsigned char *data = read_file(eq + 1, &size);
            n = (size_t)(eq - argv[i]);
            put_entry(argv[i], n, MODE_REG | (strncmp(argv[i], "bin/", 4) ? 0644u : 0755u), data, size);
            free(data);
        } else if (n > 1 && argv[i][n - 1] == '/') {
            put_entry(argv[i], n - 1, MODE_DIR, NULL, 0);
        } else {
            die("bad entry", argv[i]);
        }
    }
    put_word(0);
    if (!outname) die("missing", "-o OUT");
    f = fopen(outname, "wb");
    if (!f) die("cannot create", outname);
    if (as_text) {
        fprintf(f, "    .section .rodata\n    .balign 4\n    .globl initrd_data\ninitrd_data:\n");
        for (k = 0; k < len; k += 4) {
            unsigned long w = out[k] | ((unsigned long)out[k + 1] << 8) | ((unsigned long)out[k + 2] << 16) |
                              ((unsigned long)out[k + 3] << 24);
            fprintf(f, "%s0x%08lx%s", k % 32 ? "," : "    .word ", w, k % 32 == 28 || k + 4 == len ? "\n" : "");
        }
    } else {
        fwrite(out, 1, len, f);
    }
    if (fclose(f)) die("cannot write", outname);
    return 0;
}
