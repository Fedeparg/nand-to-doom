/* Links, permission bits, times, file system size and the process list. */
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <utime.h>
#include <sys/procinfo.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/time.h>
#include "sys.h"

int linkat(int olddirfd, const char *from, int newdirfd, const char *to, int flags)
{
    return __sys_linkat(olddirfd, from, newdirfd, to, flags);
}

int link(const char *from, const char *to)
{
    return __sys_linkat(AT_FDCWD, from, AT_FDCWD, to, 0);
}

int fchmodat(int dirfd, const char *path, mode_t mode, int flags)
{
    return __sys_fchmodat(dirfd, path, mode, flags);
}

int chmod(const char *path, mode_t mode)
{
    return __sys_fchmodat(AT_FDCWD, path, mode, 0);
}

int utimensat(int dirfd, const char *path, const struct timespec times[2], int flags)
{
    if (!path) {
        errno = EINVAL;
        return -1;
    }
    return __sys_utimensat(dirfd, path, times, flags);
}

int futimens(int fd, const struct timespec times[2])
{
    return __sys_utimensat(fd, NULL, times, 0);
}

int utimes(const char *path, const struct timeval times[2])
{
    struct timespec ts[2];
    int i;

    if (!times)
        return utimensat(AT_FDCWD, path, NULL, 0);
    for (i = 0; i < 2; i++) {
        if (times[i].tv_usec < 0 || times[i].tv_usec > 999999) {
            errno = EINVAL;
            return -1;
        }
        ts[i].tv_sec = times[i].tv_sec;
        ts[i].tv_nsec = times[i].tv_usec * 1000;
    }
    return utimensat(AT_FDCWD, path, ts, 0);
}

int utime(const char *path, const struct utimbuf *times)
{
    struct timespec ts[2];

    if (!times)
        return utimensat(AT_FDCWD, path, NULL, 0);
    ts[0].tv_sec = times->actime;
    ts[1].tv_sec = times->modtime;
    ts[0].tv_nsec = ts[1].tv_nsec = 0;
    return utimensat(AT_FDCWD, path, ts, 0);
}

int statfs(const char *path, struct statfs *st)
{
    return __sys_statfs(path, st);
}

int procinfo(int index, struct n2d_procinfo *info)
{
    return __sys_procinfo(index, info);
}
