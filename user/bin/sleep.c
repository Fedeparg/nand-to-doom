/* sleep seconds[.fraction][smhd]... */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "util.h"

int main(int argc, char **argv)
{
    double total = 0;
    struct timespec ts, rem;
    int i;

    progname = "sleep";
    if (argc < 2)
        usage("seconds...");
    for (i = 1; i < argc; i++) {
        char *end;
        double v = strtod(argv[i], &end);
        double unit = 1;
        if (*end == 'm')
            unit = 60;
        else if (*end == 'h')
            unit = 3600;
        else if (*end == 'd')
            unit = 86400;
        if (end == argv[i] || v < 0 || (*end && (!strchr("smhd", *end) || end[1])))
            die(1, "invalid interval %s", argv[i]);
        total += v * unit;
    }
    ts.tv_sec = (time_t)total;
    ts.tv_nsec = (long)((total - (double)ts.tv_sec) * 1e9);
    while (nanosleep(&ts, &rem) && errno == EINTR)
        ts = rem;
    return 0;
}
