#include "mini.h"

static int copy(int fd, const char *name)
{
    static char b[4096];
    int n;
    while ((n = sys_read(fd, b, sizeof b)) > 0)
        if (sys_write(1, b, (u32)n) != n) return 1;
    if (n < 0) dprint(2, "cat: %s: error %d\n", name, -n);
    return n < 0;
}

int main(int argc, char **argv);
int main(int argc, char **argv)
{
    int i, r = 0;
    if (argc < 2) return copy(0, "stdin");
    for (i = 1; i < argc; i++) {
        int fd = sys_open(argv[i], N2D_O_RDONLY);
        if (fd < 0) {
            dprint(2, "cat: %s: error %d\n", argv[i], -fd);
            r = 1;
            continue;
        }
        r |= copy(fd, argv[i]);
        sys_close(fd);
    }
    return r;
}
