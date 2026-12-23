#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

int main(void)
{
    static const long long when[] = { 0, 951782400, 1798070400, 4102444799LL, -1 };
    char buf[64];
    int i;

    for (i = 0; i < 5; i++) {
        time_t t = when[i];
        struct tm *tm = gmtime(&t);
        strftime(buf, sizeof buf, "%F %T %a %j", tm);
        printf("%s %d\n", buf, mktime(tm) == t);
    }
    {   /* 1900 + tm_year does not fit in a 32-bit long */
        struct tm tm;
        memset(&tm, 0, sizeof tm);
        tm.tm_year = INT_MAX;
        tm.tm_mday = 1;
        strftime(buf, sizeof buf, "%Y %G", &tm);
        printf("%s %d\n", buf, mktime(&tm) == -1);
    }
    return 0;
}
