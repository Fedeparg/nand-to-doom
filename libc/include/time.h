#ifndef _TIME_H
#define _TIME_H
#include <stddef.h>
#include <n2d/abi.h>
typedef long long time_t;
typedef long long clock_t;
typedef int clockid_t;
#define CLOCKS_PER_SEC 1000000
#define CLOCK_REALTIME N2D_CLOCK_REALTIME
#define CLOCK_MONOTONIC N2D_CLOCK_MONOTONIC
struct timespec {           /* same layout as struct n2d_timespec */
    time_t tv_sec;
    long tv_nsec;
    int __pad;
};
struct tm {
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;
    int tm_year;
    int tm_wday;
    int tm_yday;
    int tm_isdst;
};
clock_t clock(void);
double difftime(time_t a, time_t b);
time_t mktime(struct tm *tm);
time_t time(time_t *t);
char *asctime(const struct tm *tm);
char *ctime(const time_t *t);
struct tm *gmtime(const time_t *t);
struct tm *localtime(const time_t *t);
size_t strftime(char *s, size_t max, const char *fmt, const struct tm *tm);
/* POSIX */
struct tm *gmtime_r(const time_t *t, struct tm *out);
struct tm *localtime_r(const time_t *t, struct tm *out);
int clock_gettime(clockid_t id, struct timespec *ts);
int nanosleep(const struct timespec *req, struct timespec *rem);
#endif
