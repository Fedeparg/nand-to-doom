/* Calendar conversions on the proleptic Gregorian calendar, UTC only. 64-bit
 * division is done with __udivmod16, so no runtime helper is needed. */
#include <errno.h>
#include <limits.h>
#include "time_impl.h"
#include "format.h"

#define DAYS_400 146097
#define MAXDAYS 700000000000LL   /* keeps tm_year within an int */

struct tm *gmtime_r(const time_t *t, struct tm *out)
{
    static const int mlen[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    long long v = *t;
    int neg = v < 0;
    uint64_t u = neg ? (uint64_t)(-(v + 1)) : (uint64_t)v;
    uint32_t r, secs;
    uint64_t q;
    long long days, cycles;
    long y;
    int d, m, len;

    /* 86400 = 128 * 675 */
    q = __udivmod16(u >> 7, 675, &r);
    secs = r * 128 + (uint32_t)(u & 127);
    days = (long long)q;
    if (neg) {
        days = -days - 1;
        secs = 86399 - secs;
    }
    if (days > MAXDAYS || days < -MAXDAYS) {
        errno = ERANGE;
        return NULL;
    }
    out->tm_hour = (int)(secs / 3600);
    out->tm_min = (int)(secs / 60 % 60);
    out->tm_sec = (int)(secs % 60);
    /* 1970-01-01 was a Thursday; DAYS_400 is a multiple of 7 */
    u = (uint64_t)(days + (long long)DAYS_400 * 5000000);
    __udivmod16(u + 4, 7, &r);
    out->tm_wday = (int)r;
    /* 146097 = 49 * 2982 - 21 is too large for one 16-bit divisor: 3 * 48699 */
    q = __udivmod16(u, 3, &r);
    {
        uint32_t r2;
        q = __udivmod16(q, 48699, &r2);
        d = (int)(r2 * 3 + r);
    }
    cycles = (long long)q - 5000000;
    y = 1970;
    for (;;) {
        len = 365 + __is_leap(y);
        if (d < len)
            break;
        d -= len;
        y++;
    }
    out->tm_yday = d;
    for (m = 0; ; m++) {
        len = mlen[m] + (m == 1 && __is_leap(y));
        if (d < len)
            break;
        d -= len;
    }
    out->tm_mon = m;
    out->tm_mday = d + 1;
    cycles = cycles * 400 + y - 1900;
    if (cycles > INT_MAX || cycles < INT_MIN) {
        errno = ERANGE;
        return NULL;
    }
    out->tm_year = (int)cycles;
    out->tm_isdst = 0;
    return out;
}

static struct tm shared_tm;

struct tm *gmtime(const time_t *t) { return gmtime_r(t, &shared_tm); }
struct tm *localtime_r(const time_t *t, struct tm *out) { return gmtime_r(t, out); }
struct tm *localtime(const time_t *t) { return gmtime_r(t, &shared_tm); }
