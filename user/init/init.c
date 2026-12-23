/* init, process 1.
 *
 * With /etc/autorun (test and batch mode): runs it with sh and powers the
 * machine off with its status.
 * Otherwise: runs /etc/rc, then keeps a shell on the console. Orphans are
 * reaped all along. SIGUSR1 powers off, SIGUSR2 reboots (see poweroff). */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "util.h"

static volatile sig_atomic_t request;   /* 0, or how + 1 */

static void on_signal(int sig)
{
    request = sig == SIGUSR1 ? RB_POWER_OFF + 1 : RB_AUTOBOOT + 1;
}

static void pause_ms(int ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static void shut_down(int how)
{
    int i, status;

    puts(how == RB_POWER_OFF ? "init: powering off" : "init: rebooting");
    fflush(stdout);
    sync();
    if (!kill(-1, SIGTERM)) {
        for (i = 0; i < 20; i++) {
            while (waitpid(-1, &status, WNOHANG) > 0)
                ;
            if (kill(-1, 0))
                break;
            pause_ms(50);
        }
        kill(-1, SIGKILL);
    }
    sync();
    reboot(how);
    warn_errno("reboot");
}

/* Runs a program on the console; returns its wait status. */
static int run(const char *path, char *const argv[])
{
    pid_t pid = fork();
    int status = 0;

    if (pid == 0) {
        signal(SIGUSR1, SIG_DFL);
        signal(SIGUSR2, SIG_DFL);
        execv(path, argv);
        warn_errno(path);
        _exit(127);
    }
    if (pid < 0) {
        warn_errno("fork");
        return 127 << 8;
    }
    for (;;) {
        pid_t r = wait(&status);        /* also reaps every orphan */
        if (r == pid)
            return status;
        if (r < 0 && errno != EINTR)
            return 127 << 8;
        if (request)
            shut_down(request - 1);
    }
}

static void install(int sig)
{
    struct sigaction act;
    memset(&act, 0, sizeof act);
    act.sa_handler = on_signal;
    sigemptyset(&act.sa_mask);
    sigaction(sig, &act, NULL);
}

static void console(void)
{
    int fd = open("/dev/console", O_RDWR);
    if (fd < 0)
        return;
    if (fd != 0)
        dup2(fd, 0);
    if (fd != 1)
        dup2(fd, 1);
    if (fd != 2)
        dup2(fd, 2);
    if (fd > 2)
        close(fd);
}

int main(void)
{
    static const char *const dirs[] = { "/tmp", "/home", "/etc", "/var" };
    char *autorun[] = { "/bin/sh", "/etc/autorun", NULL };
    char *rc[] = { "/bin/sh", "/etc/rc", NULL };
    char *shell[] = { "/bin/sh", "-l", NULL };
    size_t i;
    struct stat st;
    int status, quick = 0;

    progname = "init";
    console();
    if (getpid() != 1) {
        warn("must run as process 1");
        return 1;
    }
    install(SIGUSR1);
    install(SIGUSR2);
    for (i = 0; i < sizeof dirs / sizeof *dirs; i++)
        mkdir(dirs[i], 0755);           /* the kernel makes /dev itself */
    setenv("PATH", "/bin:/usr/bin", 1);
    setenv("HOME", "/home", 1);
    setenv("TERM", "vt100", 1);
    if (!stat("/etc/autorun", &st)) {
        status = run(autorun[0], autorun);
        sync();
        if (WIFEXITED(status) && !WEXITSTATUS(status))
            reboot(RB_POWER_OFF);
        /* the exit status of pid 1 is what the machine halts with */
        return WIFEXITED(status) ? WEXITSTATUS(status) : 128;
    }
    if (!stat("/etc/rc", &st))
        run(rc[0], rc);
    if (chdir("/home"))
        warn_errno("/home");
    for (;;) {
        time_t start = time(NULL);
        puts("init: starting /bin/sh");
        fflush(stdout);
        run(shell[0], shell);
        if (request)
            shut_down(request - 1);
        /* do not spin if the shell cannot run */
        if (time(NULL) - start < 1 && ++quick > 3)
            pause_ms(1000);
    }
}
