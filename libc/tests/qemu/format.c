/* The ILP32 paths that the LP64 host tests cannot reach, with fixed answers. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <inttypes.h>
#include <limits.h>
#include <errno.h>
#include "check.h"

#define FMT(want, ...) do { \
        char b[128]; \
        snprintf(b, sizeof b, __VA_ARGS__); \
        if (strcmp(b, want)) { printf("line %d: got [%s] want [%s]\n", __LINE__, b, want); failures++; } \
    } while (0)

int main(void)
{
    char *end;
    long l = 0;
    long long ll = 0;
    double d = 0;
    float f = 0;
    size_t z = 0;
    int64_t i64 = 0;
    union { double d; unsigned long long u; } v;

    CHECK(sizeof(long) == 4 && sizeof(void *) == 4 && sizeof(long long) == 8);
    CHECK((char)-1 == 255);
    FMT("-2147483648 4294967295 4294967295", "%ld %lu %zu", LONG_MIN, ULONG_MAX, (size_t)-1);
    FMT("-9223372036854775808 18446744073709551615", "%lld %llu", LLONG_MIN, ULLONG_MAX);
    FMT("ffffffffffffffff 1777777777777777777777 0x100000000", "%llx %llo %#llx", ~0ULL, ~0ULL, 1ULL << 32);
    FMT("1 -5000000000 7 2", "%d %lld %d %ld", 1, -5000000000LL, 7, 2L);
    FMT("5000000000|123456789012", "%" PRId64 "|%" PRIu64, (int64_t)5000000000LL, (uint64_t)123456789012ULL);
    FMT("0x1234", "%p", (void *)0x1234);
    FMT("42 3", "%" PRIdPTR " %td", (intptr_t)42, (ptrdiff_t)3);

    FMT("3.141593 -2.500000e+00 1e-10 1E+20", "%f %e %g %G", 3.14159265358979, -2.5, 1e-10, 1e20);
    FMT("0.1000000000000000055511151231257827", "%.34f", 0.1);
    FMT("1.7976931348623157e+308 4.94066e-324", "%.17g %g", 1.7976931348623157e308, 4.9406564584124654e-324);
    FMT("0 2 2 10.00", "%.0f %.0f %.0f %.2f", 0.5, 1.5, 2.5, 9.999);
    FMT("0x1.8p+1 inf -inf", "%a %f %f", 3.0, 1e308 * 10.0, -1e308 * 10.0);

    errno = 0;
    CHECK(strtol("2147483647", NULL, 10) == LONG_MAX && !errno);
    CHECK(strtol("2147483648", NULL, 10) == LONG_MAX && errno == ERANGE);
    errno = 0;
    CHECK(strtol("-2147483648", NULL, 10) == LONG_MIN && !errno);
    CHECK(strtol("-2147483649", NULL, 10) == LONG_MIN && errno == ERANGE);
    errno = 0;
    CHECK(strtoul("-1", &end, 10) == ULONG_MAX && !errno && !*end);
    CHECK(strtoul("4294967296", NULL, 10) == ULONG_MAX && errno == ERANGE);
    CHECK(strtoll("-9223372036854775808", NULL, 10) == LLONG_MIN);
    CHECK(strtoull("0xffffffffffffffff", NULL, 0) == ULLONG_MAX);
    CHECK(atoi("-123") == -123 && atoll("123456789012345") == 123456789012345LL);

    v.d = strtod("0.1", &end);
    CHECK(v.u == 0x3fb999999999999aULL && !*end);
    v.d = strtod("2.2250738585072014e-308", NULL);
    CHECK(v.u == 0x0010000000000000ULL);
    v.d = atof("1e23");
    CHECK(v.u == 0x44b52d02c7e14af6ULL);

    CHECK(sscanf("-7 123456789012 2.5 3.25 99 -5000000000", "%ld %lld %lf %f %zu %" SCNd64,
                 &l, &ll, &d, &f, &z, &i64) == 6);
    FMT("-7 123456789012 2.5 3.25 99 -5000000000", "%ld %lld %g %g %zu %lld",
        l, ll, d, (double)f, z, (long long)i64);

    if (!failures)
        puts("format ok");
    return failures != 0;
}
