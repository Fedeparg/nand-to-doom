#include <stdlib.h>
#include <errno.h>
#include <unistd.h>
#include <sys/wait.h>

int system(const char *cmd)
{
    pid_t pid;
    int status;

    if (!cmd)
        return access("/bin/sh", X_OK) == 0;
    pid = fork();
    if (pid < 0)
        return -1;
    if (!pid) {
        char sh[] = "sh", dash_c[] = "-c";
        char *argv[4];
        argv[0] = sh;
        argv[1] = dash_c;
        argv[2] = (char *)cmd;
        argv[3] = NULL;
        execve("/bin/sh", argv, environ);
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR)
            return -1;
    return status;
}
