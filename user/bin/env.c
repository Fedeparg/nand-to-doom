/* env [-i] [-u name] [name=value...] [command [arg...]] */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "util.h"

extern char **environ;

int main(int argc, char **argv)
{
    static char *empty[1];
    int i = 1;

    progname = "env";
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "-i") || !strcmp(argv[i], "-")) {
            environ = empty;
        } else if (!strcmp(argv[i], "-u") && i + 1 < argc) {
            unsetenv(argv[++i]);
        } else {
            usage("[-i] [-u name] [name=value...] [command [arg...]]");
        }
    }
    for (; i < argc && strchr(argv[i], '='); i++)
        if (putenv(argv[i]))
            die(125, "cannot set %s", argv[i]);
    if (i < argc) {
        execvp(argv[i], argv + i);
        warn_errno(argv[i]);
        return errno == ENOENT ? 127 : 126;
    }
    for (i = 0; environ && environ[i]; i++)
        puts(environ[i]);
    return finish_output(0);
}
