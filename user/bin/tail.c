/* tail [-n [+]lines | -c [+]bytes | -lines] [-f] [file...] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "util.h"

static void tail_stream(FILE *f, long count, int bytes, int from_start)
{
    struct buf all = { NULL, 0, 0 };
    size_t start, n;
    int c;

    if (from_start) {
        long skip = count > 0 ? count - 1 : 0;
        while (skip > 0 && (c = getc(f)) != EOF)
            if (bytes || c == '\n')
                skip--;
        while ((c = getc(f)) != EOF)
            putchar(c);
        return;
    }
    while ((c = getc(f)) != EOF) {
        buf_addc(&all, c);
        /* keep memory bounded on long inputs */
        if (bytes && all.n > (size_t)count * 2 + 4096) {
            memmove(all.p, all.p + all.n - (size_t)count, (size_t)count);
            all.n = (size_t)count;
        }
    }
    n = all.n;
    if (bytes) {
        start = n > (size_t)count ? n - (size_t)count : 0;
    } else {
        long lines = 0;
        start = n;
        if (count > 0) {
            while (start > 0) {
                if (all.p[start - 1] == '\n' && start < n && ++lines == count)
                    break;
                start--;
            }
        }
    }
    if (n > start)
        fwrite(all.p + start, 1, n - start, stdout);
    buf_free(&all);
}

int main(int argc, char **argv)
{
    int i = 1, bytes = 0, from_start = 0, follow = 0, status = 0, first = 1, multi;
    long count = 10;

    progname = "tail";
    for (; i < argc && (argv[i][0] == '-' || argv[i][0] == '+') && argv[i][1]; i++) {
        const char *a = argv[i] + 1;
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        if (!strcmp(argv[i], "-f")) {
            follow = 1;
            continue;
        }
        if (argv[i][0] == '+') {
            from_start = 1;
        } else if (*a == 'n' || *a == 'c') {
            bytes = *a == 'c';
            a = a[1] ? a + 1 : (i + 1 < argc ? argv[++i] : "");
            if (*a == '+') {
                from_start = 1;
                a++;
            } else if (*a == '-') {
                a++;
            }
        }
        if (!parse_count(a, &count) || count < 0)
            usage("[-f] [-n [+]lines | -c [+]bytes] [file...]");
    }
    multi = argc - i > 1;
    do {
        const char *name = i < argc ? argv[i] : "-";
        FILE *f = open_input(name);

        if (!f) {
            status = 1;
            continue;
        }
        if (multi) {
            printf("%s==> %s <==\n", first ? "" : "\n",
                   strcmp(name, "-") ? name : "standard input");
            first = 0;
        }
        tail_stream(f, count, bytes, from_start);
        if (follow && i + 1 >= argc) {
            for (;;) {
                int c;
                clearerr(f);
                while ((c = getc(f)) != EOF)
                    putchar(c);
                if (fflush(stdout))
                    return 1;
                sleep(1);
            }
        }
        close_input(f);
    } while (++i < argc);
    return finish_output(status);
}
