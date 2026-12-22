/* crt0: arguments, environment, stack alignment */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include "check.h"

int main(int argc, char **argv)
{
    long long aligned[2];

    CHECK(argc == 4);
    CHECK(!strcmp(argv[1], "one") && !strcmp(argv[2], "two words"));
    CHECK(argv[argc] == NULL);
    CHECK(getenv("N2D_TEST") && !strcmp(getenv("N2D_TEST"), "hello"));
    CHECK(environ != NULL && getenv("NOT_THERE") == NULL);
    CHECK(((uintptr_t)aligned & 7) == 0);
    CHECK(setenv("X", "y", 1) == 0 && !strcmp(getenv("X"), "y"));
    if (!failures)
        puts("start ok");
    return failures != 0;
}
