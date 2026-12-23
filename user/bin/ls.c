/* ls [-1aAdFlRrStU] [file...] */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "util.h"

struct entry {
    char *name;
    struct stat st;
};

static int all, almost, dir_itself, classify, longfmt, recursive, reverse, by_size, by_time,
    unsorted, one, status, printed;

static int compare(const void *a, const void *b)
{
    const struct entry *x = a, *y = b;
    int r = 0;

    if (by_time)
        r = x->st.st_mtime < y->st.st_mtime ? 1 : x->st.st_mtime > y->st.st_mtime ? -1 : 0;
    else if (by_size)
        r = x->st.st_size < y->st.st_size ? 1 : x->st.st_size > y->st.st_size ? -1 : 0;
    if (!r)
        r = strcmp(x->name, y->name);
    return reverse ? -r : r;
}

static char type_char(unsigned mode)
{
    if (S_ISDIR(mode))
        return 'd';
    if (S_ISCHR(mode))
        return 'c';
    if (S_ISBLK(mode))
        return 'b';
    if (S_ISFIFO(mode))
        return 'p';
    return '-';
}

static const char *suffix(unsigned mode)
{
    if (!classify)
        return "";
    if (S_ISDIR(mode))
        return "/";
    if (S_ISFIFO(mode))
        return "|";
    return S_ISREG(mode) && (mode & 0111) ? "*" : "";
}

static void print_long(const struct entry *e)
{
    char perm[11], when[32];
    unsigned m = (unsigned)e->st.st_mode;
    time_t t = (time_t)e->st.st_mtime, now = time(NULL);
    struct tm *tm = localtime(&t);
    int i;

    perm[0] = type_char(m);
    for (i = 0; i < 9; i++)
        perm[1 + i] = (m & (0400u >> i)) ? "rwxrwxrwx"[i] : '-';
    perm[10] = 0;
    if (tm)
        strftime(when, sizeof when,
                 t > now - 15552000 && t <= now + 3600 ? "%b %e %H:%M" : "%b %e  %Y", tm);
    else
        strcpy(when, "?");
    printf("%s %2lu %lu %lu %8lu %s %s%s\n", perm, (unsigned long)e->st.st_nlink,
           (unsigned long)e->st.st_uid, (unsigned long)e->st.st_gid,
           (unsigned long)e->st.st_size, when, e->name, suffix(m));
}

/* The columns that a name takes: its characters, not the bytes of their UTF-8. */
static int columns(const char *s)
{
    int n = 0;

    for (; *s; s++)
        n += ((unsigned char)*s & 0xc0) != 0x80;
    return n;
}

static void print_entries(struct entry *v, int n)
{
    int i, cols = 80, width = 0, rows, per, r, c;
    struct winsize ws;

    if (!unsorted && n > 1)
        qsort(v, (size_t)n, sizeof *v, compare);
    if (n)
        printed = 1;
    if (longfmt) {
        for (i = 0; i < n; i++)
            print_long(&v[i]);
        return;
    }
    if (one) {
        for (i = 0; i < n; i++)
            printf("%s%s\n", v[i].name, suffix((unsigned)v[i].st.st_mode));
        return;
    }
    if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_col)
        cols = ws.ws_col;
    for (i = 0; i < n; i++) {
        int w = columns(v[i].name) + (int)strlen(suffix((unsigned)v[i].st.st_mode));
        if (w > width)
            width = w;
    }
    width += 2;
    per = cols / width ? cols / width : 1;
    rows = (n + per - 1) / per;
    for (r = 0; r < rows; r++) {
        for (c = 0; (i = c * rows + r) < n; c++) {
            const char *s = suffix((unsigned)v[i].st.st_mode);
            if (i + rows < n)
                printf("%s%-*s", v[i].name, width - columns(v[i].name), s);
            else
                printf("%s%s", v[i].name, s);
        }
        putchar('\n');
    }
}

static void list_dir(const char *path, int header)
{
    DIR *d = opendir(path);
    struct entry *v = NULL;
    int n = 0, cap = 0, i;
    struct dirent *de;
    unsigned long blocks = 0;

    if (!d) {
        warn_errno(path);
        status = 2;
        return;
    }
    if (header) {
        printf("%s%s:\n", printed ? "\n" : "", path);
        printed = 1;
    }
    /* "." and ".." are not returned by every system: supply them */
    for (i = 0; all && i < 2; i++) {
        char *full = path_join(path, i ? ".." : ".");
        v = xrealloc(v, (size_t)(cap = n + 16) * sizeof *v);
        v[n].name = xstrdup(i ? ".." : ".");
        if (stat(full, &v[n].st))
            memset(&v[n].st, 0, sizeof v[n].st);
        n++;
        free(full);
    }
    while ((de = readdir(d)) != NULL) {
        char *full;
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        if (de->d_name[0] == '.' && !all && !almost)
            continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 32;
            v = xrealloc(v, (size_t)cap * sizeof *v);
        }
        v[n].name = xstrdup(de->d_name);
        full = path_join(path, de->d_name);
        if (stat(full, &v[n].st)) {
            warn_errno(full);
            memset(&v[n].st, 0, sizeof v[n].st);
        }
        free(full);
        n++;
    }
    closedir(d);
    if (longfmt) {
        for (i = 0; i < n; i++)
            blocks += (unsigned long)v[i].st.st_blocks;
        printf("total %lu\n", blocks / 2);
    }
    print_entries(v, n);
    if (recursive)
        for (i = 0; i < n; i++)
            if (S_ISDIR(v[i].st.st_mode) && strcmp(v[i].name, ".") && strcmp(v[i].name, "..")) {
                char *full = path_join(path, v[i].name);
                list_dir(full, 1);
                free(full);
            }
    for (i = 0; i < n; i++)
        free(v[i].name);
    free(v);
}

int main(int argc, char **argv)
{
    int i = 1, nfiles = 0, ndirs = 0;
    struct entry *files, *dirs;
    static char *dot[] = { ".", NULL };
    char **names;
    int count;

    progname = "ls";
    one = !isatty(1);
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o;
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (o = argv[i] + 1; *o; o++) {
            switch (*o) {
            case '1': one = 1; break;
            case 'C': one = 0; break;
            case 'a': all = 1; break;
            case 'A': almost = 1; break;
            case 'd': dir_itself = 1; break;
            case 'F': classify = 1; break;
            case 'l': longfmt = 1; break;
            case 'R': recursive = 1; break;
            case 'r': reverse = 1; break;
            case 'S': by_size = 1; break;
            case 't': by_time = 1; break;
            case 'U': unsorted = 1; break;
            default: usage("[-1aAdFlRrStU] [file...]");
            }
        }
    }
    names = i < argc ? argv + i : dot;
    count = i < argc ? argc - i : 1;
    files = xmalloc((size_t)count * sizeof *files);
    dirs = xmalloc((size_t)count * sizeof *dirs);
    for (i = 0; i < count; i++) {
        struct entry e;
        e.name = names[i];
        if (stat(names[i], &e.st)) {
            warn_errno(names[i]);
            status = 2;
        } else if (S_ISDIR(e.st.st_mode) && !dir_itself) {
            dirs[ndirs++] = e;
        } else {
            files[nfiles++] = e;
        }
    }
    print_entries(files, nfiles);
    if (!unsorted && ndirs > 1)
        qsort(dirs, (size_t)ndirs, sizeof *dirs, compare);
    for (i = 0; i < ndirs; i++)
        list_dir(dirs[i].name, count > 1 || recursive);
    return finish_output(status);
}
