#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void last(void) { puts("atexit: first registered, runs last"); }
static void first(void) { printf("atexit: "); puts("second registered, runs first"); }

int main(void)
{
    atexit(last);
    atexit(first);
    printf("hello, %s\n", "world");
    fflush(stdout);
    write(1, "direct write\n", 13);
    fputs("buffered ", stdout);
    fputc('o', stdout);
    fputc('k', stdout);
    putchar('\n');
    fprintf(stderr, "to stderr %d\n", 1);
    return 3;
}
