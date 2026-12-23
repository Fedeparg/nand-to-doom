#include "time_impl.h"

/* floor(a / b) for b > 0 */
static long long floordiv(long a, long b)
{
    return a >= 0 ? a / b : -((-(a + 1)) / b) - 1;
}

/* Days from 1970-01-01 to January 1st of year y. */
static long long days_to_year(long y)
{
    long p = y - 1;
    return 365LL * ((long long)y - 1970)
        + (floordiv(p, 4) - 1969 / 4)
        - (floordiv(p, 100) - 1969 / 100)
        + (floordiv(p, 400) - 1969 / 400);
}

time_t mktime(struct tm *tm)
{
    static const int before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    long mon = tm->tm_mon, year, carry;
    long long days, t;
    time_t result;

    carry = (long)floordiv(mon, 12);
    mon -= carry * 12;
    year = (long)tm->tm_year + 1900 + carry;
    days = days_to_year(year) + before[mon] + (mon > 1 && __is_leap(year))
        + (long long)tm->tm_mday - 1;
    t = days * 86400 + (long long)tm->tm_hour * 3600 + (long long)tm->tm_min * 60
        + tm->tm_sec;
    result = t;
    if (!gmtime_r(&result, tm))
        return -1;
    return result;
}
