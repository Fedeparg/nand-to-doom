#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

static unsigned int serial;

static void put_serial(char *end, unsigned int v)
{
    int i;
    for (i = 0; i < 6; i++) {
        *--end = "0123456789abcdefghijklmnopqrstuv"[v & 31];
        v >>= 5;
    }
}

int mkstemp(char *tmpl)
{
    size_t n = strlen(tmpl);
    int tries;

    if (n < 6 || strcmp(tmpl + n - 6, "XXXXXX")) {
        errno = EINVAL;
        return -1;
    }
    for (tries = 0; tries < 1000; tries++) {
        int fd;
        put_serial(tmpl + n, (unsigned)getpid() * 4096U + serial++);
        fd = open(tmpl, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0 || errno != EEXIST)
            return fd;
    }
    return -1;
}

char *tmpnam(char *s)
{
    static char buf[L_tmpnam];
    if (!s)
        s = buf;
    strcpy(s, "/tmp/tXXXXXX");
    put_serial(s + strlen(s), (unsigned)getpid() * 4096U + serial++);
    return s;
}

FILE *tmpfile(void)
{
    char name[] = "/tmp/tfXXXXXX";
    int fd = mkstemp(name);
    FILE *f;

    if (fd < 0)
        return NULL;
    unlink(name);
    f = fdopen(fd, "w+");
    if (!f)
        close(fd);
    return f;
}
