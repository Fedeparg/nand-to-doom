/* stat [-c format] file...   format: %n %s %f %F %a %i %h %u %g %b %Y */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "util.h"

static const char *kind(unsigned mode, unsigned long size)
{
    if (S_ISDIR(mode))
        return "directory";
    if (S_ISCHR(mode))
        return "character special file";
    if (S_ISBLK(mode))
        return "block special file";
    if (S_ISFIFO(mode))
        return "fifo";
    return size ? "regular file" : "regular empty file";
}

static void show(const char *format, const char *name, const struct stat *st)
{
    unsigned mode = (unsigned)st->st_mode;
    const char *p;

    for (p = format; *p; p++) {
        if (*p != '%' || !p[1]) {
            putchar(*p);
            continue;
        }
        switch (*++p) {
        case 'n': fputs(name, stdout); break;
        case 's': printf("%lu", (unsigned long)st->st_size); break;
        case 'f': printf("%x", mode); break;
        case 'F': fputs(kind(mode, (unsigned long)st->st_size), stdout); break;
        case 'a': printf("%o", mode & 07777); break;
        case 'i': printf("%lu", (unsigned long)st->st_ino); break;
        case 'h': printf("%lu", (unsigned long)st->st_nlink); break;
        case 'u': printf("%lu", (unsigned long)st->st_uid); break;
        case 'g': printf("%lu", (unsigned long)st->st_gid); break;
        case 'b': printf("%lu", (unsigned long)st->st_blocks); break;
        case 'Y': printf("%lld", (long long)st->st_mtime); break;
        case '%': putchar('%'); break;
        default: printf("%%%c", *p); break;
        }
    }
}

int main(int argc, char **argv)
{
    int i = 1, status = 0;
    const char *format = NULL;

    progname = "stat";
    if (i + 1 < argc && !strcmp(argv[i], "-c")) {
        format = argv[i + 1];
        i += 2;
    }
    if (i >= argc)
        usage("[-c format] file...");
    for (; i < argc; i++) {
        struct stat st;
        if (stat(argv[i], &st)) {
            warn_errno(argv[i]);
            status = 1;
            continue;
        }
        if (format) {
            show(format, argv[i], &st);
            putchar('\n');
        } else {
            time_t t = (time_t)st.st_mtime;
            struct tm *tm = gmtime(&t);
            char when[32] = "?";
            if (tm)
                strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", tm);
            show("  File: %n\n  Size: %s\tBlocks: %b\t%F\n Inode: %i\tLinks: %h\tAccess: %a\n",
                 argv[i], &st);
            printf("Modify: %s\n", when);
        }
    }
    return finish_output(status);
}
