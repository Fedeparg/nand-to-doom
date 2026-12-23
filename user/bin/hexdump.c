/* hexdump [-C] [-v] [-n length] [-s skip] [file...] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

static int canonical, verbose;

static void line(unsigned long at, const unsigned char *p, int n)
{
    int i;

    if (canonical) {
        printf("%08lx ", at);
        for (i = 0; i < 16; i++) {
            if (i == 8)
                putchar(' ');
            if (i < n)
                printf(" %02x", p[i]);
            else
                printf("   ");
        }
        printf("  |");
        for (i = 0; i < n; i++)
            putchar(p[i] >= 32 && p[i] < 127 ? p[i] : '.');
        puts("|");
    } else {
        printf("%07lx", at);
        for (i = 0; i < 16; i += 2) {
            if (i < n)
                printf(" %04x", (unsigned)p[i] | (unsigned)(i + 1 < n ? p[i + 1] : 0) << 8);
            else
                printf("     ");
        }
        putchar('\n');
    }
}

int main(int argc, char **argv)
{
    int i = 1, n = 0, c, status = 0, star = 0, have_prev = 0;
    unsigned char buf[16], prev[16];
    unsigned long at = 0;
    long limit = -1, skip = 0;

    progname = "hexdump";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "-C"))
            canonical = 1;
        else if (!strcmp(argv[i], "-v"))
            verbose = 1;
        else if (!strcmp(argv[i], "-n") && i + 1 < argc)
            limit = strtol(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc)
            skip = strtol(argv[++i], NULL, 0);
        else
            usage("[-Cv] [-n length] [-s skip] [file...]");
    }
    do {
        FILE *f = open_input(i < argc ? argv[i] : "-");
        if (!f) {
            status = 1;
            continue;
        }
        while (limit && (c = getc(f)) != EOF) {
            if (skip > 0) {
                skip--;
                at++;
                continue;
            }
            if (limit > 0)
                limit--;
            buf[n++] = (unsigned char)c;
            if (n < 16)
                continue;
            if (!verbose && have_prev && !memcmp(buf, prev, 16)) {
                if (!star)
                    puts("*");
                star = 1;
            } else {
                line(at, buf, n);
                star = 0;
            }
            memcpy(prev, buf, 16);
            have_prev = 1;
            at += 16;
            n = 0;
        }
        close_input(f);
    } while (++i < argc);
    if (n) {
        line(at, buf, n);
        at += (unsigned long)n;
    }
    if (at)
        printf(canonical ? "%08lx\n" : "%07lx\n", at);
    return finish_output(status);
}
