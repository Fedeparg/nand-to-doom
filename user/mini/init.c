/* pid 1. Runs the command in /etc/autorun and powers off with its status, or
 * else keeps a shell running on the console. */
#include "mini.h"

static int run(char **argv)
{
    char *env[3];
    int pid, st = 0, r;

    env[0] = "PATH=/bin";
    env[1] = "HOME=/";
    env[2] = NULL;
    pid = sys_fork();
    if (pid == 0) {
        r = sys_execve(argv[0], argv, env);
        dprint(2, "init: cannot run %s: error %d\n", argv[0], -r);
        sys_exit(127);
    }
    if (pid < 0) return pid;
    /* also reaps every orphan */
    do r = sys_wait4(-1, &st, 0);
    while (r != pid && r != -N2D_ECHILD);
    return st;
}

int main(void);
int main(void)
{
    static char cmd[128];
    char *argv[8];
    int fd = sys_open("/etc/autorun", N2D_O_RDONLY), n, argc = 0, st;
    char *p = cmd;

    if (fd < 0) {
        dprint(1, "init: starting /bin/sh\n");
        for (;;) {
            argv[0] = "/bin/sh";
            argv[1] = NULL;
            run(argv);
        }
    }
    n = sys_read(fd, cmd, sizeof cmd - 1);
    sys_close(fd);
    if (n <= 0) return 1;
    while (*p && argc < 7) {
        while (*p == ' ' || *p == '\n') *p++ = 0;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\n') p++;
    }
    argv[argc] = NULL;
    dprint(1, "init: running %s\n", argv[0]);
    st = run(argv);
    dprint(1, "init: done, status %x\n", st);
    if (st == 0) SC1(SYS_reboot, 0);
    return WSIG(st) ? 128 : WCODE(st);
}
