#include "time_impl.h"

/* floor(a / b) for 0 < b < 65536 */
static long long floordiv(long long a, uint32_t b)
{
    int r;
    long long q = __divmod16(a, b, &r);

    return r < 0 ? q - 1 : q;
}

/* Days from 1970-01-01 to January 1st of year y. */
static long long days_to_year(long long y)
{
    long long p = y - 1;
    return 365LL * (y - 1970)
        + (floordiv(p, 4) - 1969 / 4)
        - (floordiv(p, 100) - 1969 / 100)
        + (floordiv(p, 400) - 1969 / 400);
}

time_t mktime(struct tm *tm)
{
    static const int before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    long long mon = tm->tm_mon, year, carry, days, t;
    time_t result;

    carry = floordiv(mon, 12);
    mon -= carry * 12;
    year = (long long)tm->tm_year + 1900 + carry;
    days = days_to_year(year) + before[mon] + (mon > 1 && __is_leap(year))
        + (long long)tm->tm_mday - 1;
    t = days * 86400 + (long long)tm->tm_hour * 3600 + (long long)tm->tm_min * 60
        + tm->tm_sec;
    result = t;
    if (!gmtime_r(&result, tm))
        return -1;
    return result;
}
