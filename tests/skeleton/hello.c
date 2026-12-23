/* The program of the walking skeleton: enough libc to notice a broken layer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>

static int by_value(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

int main(int argc, char **argv)
{
    static const int start[] = {42, 7, 1, 23, 15, 4};
    int n = sizeof start / sizeof *start, i;
    int *v = malloc(sizeof start);
    double sum = 0;
    struct utsname u;

    if (!v || uname(&u))
        return 1;
    memcpy(v, start, sizeof start);
    qsort(v, (size_t)n, sizeof *v, by_value);
    printf("hello, world: %s with %d argument%s\n", argv[0], argc - 1, argc == 2 ? "" : "s");
    printf("system %s, sorted", u.sysname);
    for (i = 0; i < n; i++) {
        printf(" %d", v[i]);
        sum += 1.0 / v[i];
    }
    printf(", sum of 1/x %.12f\n", sum);
    free(v);
    return 0;
}
