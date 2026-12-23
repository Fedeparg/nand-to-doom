#include <locale.h>
#include <string.h>
#include <limits.h>

char *setlocale(int category, const char *locale)
{
    static char c[] = "C";

    if (category < LC_ALL || category > LC_TIME)
        return NULL;
    if (locale && *locale && strcmp(locale, "C") && strcmp(locale, "POSIX"))
        return NULL;
    return c;
}

struct lconv *localeconv(void)
{
    static char dot[] = ".", empty[] = "";
    static struct lconv l = {
        dot, empty, empty, empty, empty, empty, empty, empty, empty, empty,
        CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX,
        CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX
    };
    return &l;
}
