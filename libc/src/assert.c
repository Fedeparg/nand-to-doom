#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void say(const char *s)
{
    write(2, s, strlen(s));
}

void __assert_fail(const char *expr, const char *file, int line, const char *func)
{
    char num[12], *p = num + sizeof num;
    unsigned int v = (unsigned int)line;

    *--p = 0;
    do {
        *--p = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    say(file);
    say(":");
    say(p);
    say(": ");
    say(func);
    say(": Assertion `");
    say(expr);
    say("' failed.\n");
    abort();
}
