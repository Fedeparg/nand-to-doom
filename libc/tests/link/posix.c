/* Exercises the calls qemu-user cannot run. Only compiled and linked for now
 * (together with the whole library); meant to run on our own kernel. */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>

static volatile sig_atomic_t got;

static void handler(int sig)
{
    got = sig;
}

int main(void)
{
    int fds[2], status = 0, fd;
    char buf[64];
    struct stat st;
    struct dirent *e;
    DIR *d;
    pid_t pid;

    signal(SIGUSR1, handler);
    raise(SIGUSR1);
    if (got != SIGUSR1)
        return 1;
    if (pipe(fds))
        return 2;
    pid = fork();
    if (pid < 0)
        return 3;
    if (!pid) {
        write(fds[1], "child", 5);
        _exit(7);
    }
    if (read(fds[0], buf, 5) != 5 || memcmp(buf, "child", 5))
        return 4;
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 7)
        return 5;
    if (mkdir("/tmp/posix", 0777) && errno != EEXIST)
        return 6;
    fd = open("/tmp/posix/f", O_RDWR | O_CREAT | O_TRUNC, 0666);
    if (fd < 0 || write(fd, "0123456789", 10) != 10 || lseek(fd, 4, SEEK_SET) != 4)
        return 7;
    if (read(fd, buf, 2) != 2 || buf[0] != '4' || fstat(fd, &st) || st.st_size != 10)
        return 8;
    close(fd);
    d = opendir("/tmp/posix");
    if (!d)
        return 9;
    fd = 0;
    while ((e = readdir(d)) != NULL)
        fd |= !strcmp(e->d_name, "f");
    closedir(d);
    if (!fd || remove("/tmp/posix/f") || rmdir("/tmp/posix"))
        return 10;
    puts("posix ok");
    return 0;
}
