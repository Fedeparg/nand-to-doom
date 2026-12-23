#include <string.h>
#include <errno.h>
#include "stdio_impl.h"

int fputc(int c, FILE *f)
{
    unsigned char ch = (unsigned char)c;
    return __fwrite_bytes(&ch, 1, f) == 1 ? ch : EOF;
}

int putc(int c, FILE *f) { return fputc(c, f); }
int putchar(int c) { return fputc(c, stdout); }

int fputs(const char *s, FILE *f)
{
    size_t n = strlen(s);
    return __fwrite_bytes(s, n, f) == n ? 0 : EOF;
}

int puts(const char *s)
{
    if (fputs(s, stdout) == EOF || fputc('\n', stdout) == EOF)
        return EOF;
    return 0;
}

size_t fwrite(const void *p, size_t size, size_t n, FILE *f)
{
    size_t total = size * n;

    if (!total)
        return 0;
    return __fwrite_bytes(p, total, f) / size;
}

void perror(const char *s)
{
    const char *msg = strerror(errno);

    if (s && *s) {
        fputs(s, stderr);
        fputs(": ", stderr);
    }
    fputs(msg, stderr);
    fputc('\n', stderr);
}
