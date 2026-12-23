#include <time.h>
#include <errno.h>
#include <unistd.h>
#include <sys/time.h>
#include "sys.h"

int clock_gettime(clockid_t id, struct timespec *ts)
{
    return __sys_clock_gettime(id, ts);
}

time_t time(time_t *t)
{
    struct timespec ts;
    time_t v = -1;

    if (!clock_gettime(CLOCK_REALTIME, &ts))
        v = ts.tv_sec;
    if (t)
        *t = v;
    return v;
}

/* There is no CPU time system call: monotonic time since boot. */
clock_t clock(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts))
        return -1;
    return ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

int gettimeofday(struct timeval *tv, void *tz)
{
    struct timespec ts;

    (void)tz;
    if (clock_gettime(CLOCK_REALTIME, &ts))
        return -1;
    tv->tv_sec = ts.tv_sec;
    tv->tv_usec = ts.tv_nsec / 1000;
    return 0;
}

int nanosleep(const struct timespec *req, struct timespec *rem)
{
    return __sys_nanosleep(req, rem);
}

unsigned int sleep(unsigned int seconds)
{
    struct timespec req, rem;

    req.tv_sec = seconds;
    req.tv_nsec = 0;
    req.__pad = 0;
    rem = req;
    if (!nanosleep(&req, &rem))
        return 0;
    return (unsigned int)rem.tv_sec + (rem.tv_nsec != 0);
}

int usleep(useconds_t usec)
{
    struct timespec req;

    req.tv_sec = usec / 1000000;
    req.tv_nsec = (long)(usec % 1000000) * 1000;
    req.__pad = 0;
    return nanosleep(&req, NULL);
}
