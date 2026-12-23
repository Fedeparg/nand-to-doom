#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <unistd.h>

#define MAXARGS 256

int execv(const char *path, char *const argv[])
{
    return execve(path, argv, environ);
}

int execvp(const char *file, char *const argv[])
{
    const char *path = getenv("PATH"), *end;
    char full[PATH_MAX];
    size_t flen = strlen(file);
    int denied = 0;

    if (!flen) {
        errno = ENOENT;
        return -1;
    }
    if (strchr(file, '/'))
        return execv(file, argv);
    if (!path)
        path = "/bin";
    for (;;) {
        size_t dlen;
        end = strchr(path, ':');
        dlen = end ? (size_t)(end - path) : strlen(path);
        if (dlen + flen + 2 <= sizeof full) {
            memcpy(full, path, dlen);
            if (dlen)
                full[dlen++] = '/';
            memcpy(full + dlen, file, flen + 1);
            execv(full, argv);
            if (errno == EACCES)
                denied = 1;
            else if (errno != ENOENT && errno != ENOTDIR)
                return -1;
        }
        if (!end)
            break;
        path = end + 1;
    }
    errno = denied ? EACCES : ENOENT;
    return -1;
}

static int gather(char **argv, const char *first, va_list ap)
{
    int n = 0;
    const char *a = first;

    while (a) {
        if (n == MAXARGS - 1) {
            errno = E2BIG;
            return -1;
        }
        argv[n++] = (char *)a;
        a = va_arg(ap, const char *);
    }
    argv[n] = NULL;
    return 0;
}

int execl(const char *path, const char *arg, ...)
{
    char *argv[MAXARGS];
    va_list ap;
    int r;

    va_start(ap, arg);
    r = gather(argv, arg, ap);
    va_end(ap);
    return r ? r : execv(path, argv);
}

int execlp(const char *file, const char *arg, ...)
{
    char *argv[MAXARGS];
    va_list ap;
    int r;

    va_start(ap, arg);
    r = gather(argv, arg, ap);
    va_end(ap);
    return r ? r : execvp(file, argv);
}
