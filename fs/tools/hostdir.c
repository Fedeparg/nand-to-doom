/* The only part of the tools that needs POSIX: directories, modes, symlinks.
 * NO_SYMLINKS: the system has none (ours); copying one out of an image fails. */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include "common.h"

int host_stat(const char *path, struct host_info *hi)
{
    struct stat st;
    if (lstat(path, &st))
        return -1;
    hi->type = S_ISREG(st.st_mode) ? 'f' : S_ISDIR(st.st_mode) ? 'd' : S_ISLNK(st.st_mode) ? 'l' : '?';
    hi->mode = (uint32_t)st.st_mode & 07777;
    return 0;
}

static int by_name(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

char **host_list(const char *path, size_t *n)
{
    DIR *d = opendir(path);
    struct dirent *e;
    char **v = malloc(sizeof *v), **nv, *s;
    size_t count = 0, cap = 1;

    if (!d || !v) {
        free(v);
        if (d)
            closedir(d);
        return 0;
    }
    while ((e = readdir(d)) != 0) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        if (count == cap) {
            cap = cap * 2 + 16;
            nv = realloc(v, cap * sizeof *v);
            if (!nv)
                die("out of memory", 0);
            v = nv;
        }
        s = malloc(strlen(e->d_name) + 1);
        if (!s)
            die("out of memory", 0);
        strcpy(s, e->d_name);
        v[count++] = s;
    }
    closedir(d);
    qsort(v, count, sizeof *v, by_name);
    *n = count;
    return v;
}

int host_readlink(const char *path, char *buf, size_t size)
{
#ifdef NO_SYMLINKS
    (void)path, (void)buf, (void)size;
    return -1;
#else
    return (int)readlink(path, buf, size);
#endif
}

int host_mkdir(const char *path, uint32_t mode)
{
    struct host_info hi;
    if (mkdir(path, (mode_t)mode) == 0)
        return 0;
    return host_stat(path, &hi) == 0 && hi.type == 'd' ? 0 : -1;
}

int host_symlink(const char *target, const char *path)
{
#ifdef NO_SYMLINKS
    (void)target, (void)path;
    return -1;
#else
    return symlink(target, path);
#endif
}

int host_chmod(const char *path, uint32_t mode)
{
    return chmod(path, (mode_t)mode);
}
