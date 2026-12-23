/* date [-u] [-r file] [+format]. There is one time zone: UTC. */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "util.h"

int main(int argc, char **argv)
{
    int i = 1;
    const char *format = "%a %b %e %H:%M:%S UTC %Y";
    time_t t = time(NULL);
    struct tm *tm;
    char out[512];

    progname = "date";
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "-u"))
            continue;
        if (!strcmp(argv[i], "-r") && i + 1 < argc) {
            struct stat st;
            if (stat(argv[++i], &st)) {
                warn_errno(argv[i]);
                return 1;
            }
            t = (time_t)st.st_mtime;
        } else {
            usage("[-u] [-r file] [+format]");
        }
    }
    if (i < argc) {
        if (argv[i][0] != '+')
            die(1, "the clock cannot be set");
        format = argv[i] + 1;
    }
    tm = gmtime(&t);
    if (!tm)
        die(1, "time out of range");
    /* %s is not C99: expand it here */
    {
        struct buf f = { NULL, 0, 0 };
        const char *p;
        for (p = format; *p; p++) {
            if (p[0] == '%' && p[1] == 's') {
                char num[32];
                sprintf(num, "%lld", (long long)t);
                buf_puts(&f, num);
                p++;
            } else if (p[0] == '%' && p[1]) {
                buf_add(&f, p, 2);
                p++;
            } else {
                buf_addc(&f, *p);
            }
        }
        if (!strftime(out, sizeof out, buf_str(&f), tm))
            out[0] = 0;
    }
    puts(out);
    return finish_output(0);
}
