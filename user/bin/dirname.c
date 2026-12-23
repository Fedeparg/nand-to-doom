/* dirname path... */
#include <stdio.h>
#include <string.h>

#include "util.h"

int main(int argc, char **argv)
{
    int i;

    progname = "dirname";
    if (argc < 2)
        usage("path...");
    for (i = 1; i < argc; i++) {
        char *s = argv[i];
        size_t n = strlen(s);
        while (n > 1 && s[n - 1] == '/')
            n--;
        while (n && s[n - 1] != '/')
            n--;
        while (n > 1 && s[n - 1] == '/')
            n--;
        if (!n)
            puts(".");
        else
            printf("%.*s\n", (int)n, s);
    }
    return finish_output(0);
}
