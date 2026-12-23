/* du [-abhks] [path...] in KiB */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "fsutil.h"
#include "util.h"

static int all, summary, human, apparent, status;

static void report(unsigned long long bytes, const char *path)
{
    if (human) {
        static const char units[] = "BKMGT";
        unsigned long long v = bytes, rem = 0;
        int u = 0;
        while (v >= 1024 && u < 4) {
            rem = v % 1024;
            v /= 1024;
            u++;
        }
        if (u && v < 10)
            printf("%llu.%llu%c\t%s\n", v, rem * 10 / 1024, units[u], path);
        else
            printf("%llu%c\t%s\n", v, units[u], path);
    } else {
        printf("%llu\t%s\n", apparent ? bytes : (bytes + 1023) / 1024, path);
    }
}

static unsigned long long walk(const char *path, int depth)
{
    struct stat st;
    unsigned long long total;

    if (stat(path, &st)) {
        warn_errno(path);
        status = 1;
        return 0;
    }
    total = apparent ? (unsigned long long)st.st_size : (unsigned long long)st.st_blocks * 512;
    if (S_ISDIR(st.st_mode)) {
        struct vec names = { NULL, 0, 0 };
        int i;
        if (apparent)
            total = 0;
        if (list_names(path, &names)) {
            warn_errno(path);
            status = 1;
        }
        for (i = 0; i < names.n; i++) {
            char *p = path_join(path, names.v[i]);
            total += walk(p, depth + 1);
            free(p);
        }
        vec_free(&names);
    }
    if (depth == 0 || (!summary && (all || S_ISDIR(st.st_mode))))
        report(total, path);
    return total;
}

int main(int argc, char **argv)
{
    int i = 1;

    progname = "du";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o;
        for (o = argv[i] + 1; *o; o++) {
            if (*o == 'a')
                all = 1;
            else if (*o == 's')
                summary = 1;
            else if (*o == 'h')
                human = 1;
            else if (*o == 'b')
                apparent = 1;
            else if (*o != 'k')
                usage("[-abhks] [path...]");
        }
    }
    if (i == argc)
        walk(".", 0);
    for (; i < argc; i++)
        walk(argv[i], 0);
    return finish_output(status);
}
