#include <stdio.h>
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
    return 0;
}
