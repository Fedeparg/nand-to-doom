#include <stdio.h>
#include <time.h>

char *asctime(const struct tm *tm)
{
    static char buf[64];

    strftime(buf, sizeof buf, "%a %b ", tm);
    snprintf(buf + 8, sizeof buf - 8, "%2d %.2d:%.2d:%.2d %d\n", tm->tm_mday,
             tm->tm_hour, tm->tm_min, tm->tm_sec, 1900 + tm->tm_year);
    return buf;
}

char *ctime(const time_t *t)
{
    struct tm *tm = localtime(t);
    return tm ? asctime(tm) : NULL;
}
