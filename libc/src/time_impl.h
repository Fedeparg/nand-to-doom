#ifndef N2D_TIME_IMPL_H
#define N2D_TIME_IMPL_H
#include <time.h>
#include <stdint.h>
#include "format.h"

/* a / b and a % b as C defines them, for 0 < b < 65536, without a runtime helper */
static inline long long __divmod16(long long a, uint32_t b, int *rem)
{
    uint32_t r;
    uint64_t q = __udivmod16(a < 0 ? -(uint64_t)a : (uint64_t)a, b, &r);

    *rem = a < 0 ? -(int)r : (int)r;
    return a < 0 ? -(long long)q : (long long)q;
}

static inline int __is_leap(long long y)
{
    int r;

    __divmod16(y, 400, &r);
    return r % 4 == 0 && (r % 100 != 0 || r == 0);
}
#endif
