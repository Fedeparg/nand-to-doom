/* uname [-asnrvm] */
#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>

#include "util.h"

int main(int argc, char **argv)
{
    struct utsname u;
    const char *field[5];
    int show[5] = { 0, 0, 0, 0, 0 }, i, any = 0, first = 1;

    progname = "uname";
    for (i = 1; i < argc; i++) {
        const char *o;
        if (argv[i][0] != '-' || !argv[i][1])
            usage("[-asnrvm]");
        for (o = argv[i] + 1; *o; o++) {
            const char *k = strchr("snrvm", *o);
            if (*o == 'a')
                show[0] = show[1] = show[2] = show[3] = show[4] = 1;
            else if (k)
                show[k - "snrvm"] = 1;
            else
                usage("[-asnrvm]");
            any = 1;
        }
    }
    if (!any)
        show[0] = 1;
    if (uname(&u)) {
        warn_errno("uname");
        return 1;
    }
    field[0] = u.sysname;
    field[1] = u.nodename;
    field[2] = u.release;
    field[3] = u.version;
    field[4] = u.machine;
    for (i = 0; i < 5; i++)
        if (show[i]) {
            printf("%s%s", first ? "" : " ", field[i]);
            first = 0;
        }
    putchar('\n');
    return finish_output(0);
}
