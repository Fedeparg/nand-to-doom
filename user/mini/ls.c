#include "mini.h"

static int list(const char *dir)
{
    static u32 words[256];                  /* aligned for the records */
    char *b = (char *)words, path[512];
    struct n2d_stat st;
    int n, fd = sys_open(dir, N2D_O_RDONLY | N2D_O_DIRECTORY);

    if (fd < 0) {
        dprint(2, "ls: %s: error %d\n", dir, -fd);
        return 1;
    }
    while ((n = sys_getdents(fd, b, sizeof words)) > 0) {
        int at = 0;
        while (at < n) {
            struct n2d_dirent *d = (struct n2d_dirent *)(b + at);
            char t = d->d_type == 4 ? 'd' : d->d_type == 2 ? 'c' : d->d_type == 6 ? 'b' : '-';
            snprint(path, sizeof path, "%s/%s", dir, d->d_name);
            if (sys_stat(path, &st) < 0) st.st_size = 0;
            dprint(1, "%c %8u %s\n", t, st.st_size, d->d_name);
            at += d->d_reclen;
        }
    }
    sys_close(fd);
    return n < 0;
}

int main(int argc, char **argv);
int main(int argc, char **argv)
{
    int i, r = 0;
    if (argc < 2) return list(".");
    for (i = 1; i < argc; i++) r |= list(argv[i]);
    return r;
}
