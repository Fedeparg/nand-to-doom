/* Two files, a library, libm, 64-bit arithmetic, the heap, files and processes. */
#include "table.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int by_text(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

int main(void)
{
    char *words[] = { "kernel", "gate", "doom", "compiler", "shell" };
    char line[64];
    FILE *f;
    int i, status;
    pid_t pid;

    for (i = 0; i < 4; i++)
        printf("%d %.6f\n", i, table_value(i));
    printf("20! = %llu\n", factorial(20));
    qsort(words, 5, sizeof *words, by_text);
    f = fopen("words.txt", "w");
    if (!f)
        return 1;
    for (i = 0; i < 5; i++)
        fprintf(f, "%s\n", words[i]);
    fclose(f);
    f = fopen("words.txt", "r");
    while (fgets(line, sizeof line, f))
        fputs(line, stdout);
    fclose(f);
    fflush(stdout);
    pid = fork();
    if (pid == 0)
        _exit(42);
    if (waitpid(pid, &status, 0) != pid)
        return 1;
    printf("child: %d\n", WEXITSTATUS(status));
    return 0;
}
