#ifndef N2D_TIME_IMPL_H
#define N2D_TIME_IMPL_H
#include <time.h>
#include <stdint.h>

static inline int __is_leap(long long y)
{
    return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
}
#endif
