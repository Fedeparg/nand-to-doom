/* kill [-s signal | -signal] pid...   kill -l */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

static const struct { const char *name; int num; } table[] = {
    { "HUP", SIGHUP }, { "INT", SIGINT }, { "QUIT", SIGQUIT }, { "KILL", SIGKILL },
    { "USR1", SIGUSR1 }, { "SEGV", SIGSEGV }, { "USR2", SIGUSR2 }, { "PIPE", SIGPIPE },
    { "ALRM", SIGALRM }, { "TERM", SIGTERM }, { "CONT", SIGCONT }, { "STOP", SIGSTOP },
};

static int number(const char *s)
{
    long n;
    size_t i;
    if (parse_count(s, &n))
        return n >= 0 && n < 32 ? (int)n : -1;
    if (!strncmp(s, "SIG", 3))
        s += 3;
    for (i = 0; i < sizeof table / sizeof *table; i++)
        if (!strcmp(s, table[i].name))
            return table[i].num;
    return -1;
}

int main(int argc, char **argv)
{
    int i = 1, sig = SIGTERM, status = 0;
    size_t k;

    progname = "kill";
    if (argc > 1 && !strcmp(argv[1], "-l")) {
        for (k = 0; k < sizeof table / sizeof *table; k++)
            puts(table[k].name);
        return finish_output(0);
    }
    if (i + 1 < argc && !strcmp(argv[i], "-s")) {
        sig = number(argv[i + 1]);
        i += 2;
    } else if (i < argc && argv[i][0] == '-' && strcmp(argv[i], "--")) {
        sig = number(argv[i] + 1);
        i++;
    }
    if (i < argc && !strcmp(argv[i], "--"))
        i++;
    if (sig < 0 || i >= argc)
        usage("[-signal] pid...");
    for (; i < argc; i++) {
        char *end;
        long pid = strtol(argv[i], &end, 10);
        if (end == argv[i] || *end) {
            warn("%s: not a process id", argv[i]);
            status = 1;
        } else if (kill((pid_t)pid, sig)) {
            warn_errno(argv[i]);
            status = 1;
        }
    }
    return status;
}
