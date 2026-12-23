#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

char **environ;
static char **owned;    /* the array we allocated, if environ is still it */

static size_t count(void)
{
    size_t n = 0;
    while (environ && environ[n])
        n++;
    return n;
}

/* Index of the entry for name[0..len), or -1. */
static long find(const char *name, size_t len)
{
    long i;
    for (i = 0; environ && environ[i]; i++)
        if (!strncmp(environ[i], name, len) && environ[i][len] == '=')
            return i;
    return -1;
}

char *getenv(const char *name)
{
    size_t len = strlen(name);
    long i = find(name, len);
    return i < 0 ? NULL : environ[i] + len + 1;
}

/* Place entry ("name=value") into the environment. */
static int place(char *entry, size_t len)
{
    long i = find(entry, len);
    size_t n;
    char **a;

    if (i >= 0) {
        environ[i] = entry;
        return 0;
    }
    n = count();
    a = malloc((n + 2) * sizeof *a);
    if (!a)
        return -1;
    if (n)
        memcpy(a, environ, n * sizeof *a);
    a[n] = entry;
    a[n + 1] = NULL;
    if (owned && owned == environ)
        free(owned);
    environ = owned = a;
    return 0;
}

int setenv(const char *name, const char *value, int overwrite)
{
    size_t len, vlen;
    char *e;

    if (!name || !*name || strchr(name, '=')) {
        errno = EINVAL;
        return -1;
    }
    len = strlen(name);
    if (!overwrite && find(name, len) >= 0)
        return 0;
    vlen = strlen(value);
    e = malloc(len + vlen + 2);
    if (!e)
        return -1;
    memcpy(e, name, len);
    e[len] = '=';
    memcpy(e + len + 1, value, vlen + 1);
    return place(e, len);
}

int unsetenv(const char *name)
{
    size_t len;
    long i;

    if (!name || !*name || strchr(name, '=')) {
        errno = EINVAL;
        return -1;
    }
    len = strlen(name);
    while ((i = find(name, len)) >= 0)
        do
            environ[i] = environ[i + 1];
        while (environ[i++]);
    return 0;
}

int putenv(char *entry)
{
    char *eq = strchr(entry, '=');
    if (!eq)
        return unsetenv(entry);
    return place(entry, (size_t)(eq - entry));
}
