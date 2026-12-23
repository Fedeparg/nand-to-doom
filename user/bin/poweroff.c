/* poweroff [-f]; installed as reboot too. Without -f, init is asked to stop
 * the processes first. */
#include <signal.h>
#include <string.h>
#include <sys/reboot.h>
#include <time.h>
#include <unistd.h>

#include "util.h"

int main(int argc, char **argv)
{
    int again = argc && !strcmp(path_base(argv[0]), "reboot");
    int how = again ? RB_AUTOBOOT : RB_POWER_OFF;
    int force = argc > 1 && !strcmp(argv[1], "-f");
    struct timespec ts;

    progname = again ? "reboot" : "poweroff";
    if (!force && !kill(1, again ? SIGUSR2 : SIGUSR1)) {
        /* init ends this process as part of the shutdown */
        signal(SIGTERM, SIG_IGN);
        ts.tv_sec = 5;
        ts.tv_nsec = 0;
        nanosleep(&ts, NULL);
    }
    sync();
    if (reboot(how)) {
        warn_errno("reboot");
        return 1;
    }
    return 0;
}
