/* df [-hik] [path...]: 1 KiB units. Without paths, "/" and whatever else in it
 * is on another file system (there is no call that lists mounts). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>

#include "fsutil.h"
#include "util.h"

static int human, inodes, status;

static void amount(unsigned long long v, int width)
{
    char s[24];

    if (human) {
        static const char units[] = "KMGT";
        unsigned long long rem = 0;
        int u = 0;
        while (v >= 1024 && u < 3) {
            rem = v % 1024;
            v /= 1024;
            u++;
        }
        if (v < 10 && u)
            snprintf(s, sizeof s, "%llu.%llu%c", v, rem * 10 / 1024, units[u]);
        else
            snprintf(s, sizeof s, "%llu%c", v, units[u]);
    } else {
        snprintf(s, sizeof s, "%llu", v);
    }
    printf(" %*s", width, s);
}

static void report(const char *path, int listing)
{
    struct statfs f;
    struct stat st;
    unsigned long long total, avail, used;
    unsigned percent;
    char dev[24];

    if (stat(path, &st) || statfs(path, &f)) {
        warn_errno(path);
        status = 1;
        return;
    }
    if (listing && !f.f_blocks)         /* device files and the like */
        return;
    if (inodes) {
        total = f.f_files;
        avail = f.f_ffree;
    } else {
        total = (unsigned long long)f.f_blocks * f.f_bsize / 1024;
        avail = (unsigned long long)f.f_bfree * f.f_bsize / 1024;
    }
    used = total - avail;
    percent = total ? (unsigned)((used * 100 + total - 1) / total) : 0;
    snprintf(dev, sizeof dev, "dev%lu", (unsigned long)st.st_dev);
    printf("%-10s", dev);
    if (inodes) {
        printf(" %10llu %10llu %10llu", total, used, avail);
    } else {
        amount(total, 10);
        amount(used, 10);
        amount(avail, 10);
    }
    printf(" %3u%% %s\n", percent, path);
}

int main(int argc, char **argv)
{
    int i = 1;

    progname = "df";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o;
        for (o = argv[i] + 1; *o; o++) {
            if (*o == 'h')
                human = 1;
            else if (*o == 'i')
                inodes = 1;
            else if (*o != 'k' && *o != 'P')
                usage("[-hik] [path...]");
        }
    }
    printf("%-10s %10s %10s %10s %4s %s\n", "Filesystem", inodes ? "Inodes" : human ? "Size" : "1K-blocks",
           "Used", inodes ? "IFree" : "Available", "Use%", "Mounted on");
    if (i < argc) {
        for (; i < argc; i++)
            report(argv[i], 0);
    } else {
        struct vec names = { NULL, 0, 0 };
        struct stat root, st;
        int k;
        report("/", 0);
        if (!stat("/", &root) && !list_names("/", &names))
            for (k = 0; k < names.n; k++) {
                char *p = path_join("/", names.v[k]);
                if (!stat(p, &st) && st.st_dev != root.st_dev)
                    report(p, 1);
                free(p);
            }
    }
    return finish_output(status);
}
