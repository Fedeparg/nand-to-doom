/* ps: every process. There are no terminals or sessions to select by, so the
 * usual -e, -A and -f are accepted and change nothing. */
#include <errno.h>
#include <stdio.h>
#include <sys/procinfo.h>

#include "util.h"

int main(int argc, char **argv)
{
    struct n2d_procinfo p;
    int i;

    progname = "ps";
    for (i = 1; i < argc; i++) {
        const char *o = argv[i] + (argv[i][0] == '-');
        for (; *o; o++)
            if (*o != 'e' && *o != 'A' && *o != 'f' && *o != 'a' && *o != 'x')
                usage("[-eAf]");
    }
    puts("  PID  PPID S  RSS(KiB)    TIME CMD");
    for (i = 0; !procinfo(i, &p); i++) {
        unsigned long seconds = (unsigned long)(p.ticks / N2D_TIMEBASE_HZ_DEFAULT);
        unsigned long hundredths = (unsigned long)(p.ticks / (N2D_TIMEBASE_HZ_DEFAULT / 100) % 100);
        int state = p.state == N2D_PS_RUNNING ? 'R' : p.state == N2D_PS_SLEEPING ? 'S'
                    : p.state == N2D_PS_STOPPED ? 'T' : 'Z';
        printf("%5d %5d %c %9lu %4lu.%02lu %.16s\n", p.pid, p.ppid, state,
               (unsigned long)p.pages * 4, seconds, hundredths, p.name);
    }
    if (errno != ESRCH) {
        warn_errno("procinfo");
        return 1;
    }
    return finish_output(0);
}
