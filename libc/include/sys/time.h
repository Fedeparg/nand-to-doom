#ifndef _SYS_TIME_H
#define _SYS_TIME_H
#include <time.h>
struct timeval {
    time_t tv_sec;
    long tv_usec;
};
int gettimeofday(struct timeval *tv, void *tz);
int utimes(const char *path, const struct timeval times[2]);
#endif
