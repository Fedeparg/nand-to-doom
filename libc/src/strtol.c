/* Integer parsing. 64-bit values are built from 32x32->64 multiplies only, so
 * no 64-bit division helper is needed. */
#include <stdlib.h>
#include <stdint.h>
#include <inttypes.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>

static int digit_value(int c)
{
    if (isdigit(c))
        return c - '0';
    if (isalpha(c))
        return tolower(c) - 'a' + 10;
    return 99;
}

/* Parse sign, prefix and digits. Returns the magnitude; *neg and *over report
 * the sign and whether the magnitude exceeded 64 bits. */
static uint64_t parse(const char *s, char **end, int base, int *neg, int *over)
{
    const char *p = s;
    uint64_t v = 0;
    int any = 0;

    *neg = 0;
    *over = 0;
    if (base < 0 || base == 1 || base > 36) {
        errno = EINVAL;
        if (end)
            *end = (char *)s;
        return 0;
    }
    while (isspace((unsigned char)*p))
        p++;
    if (*p == '+' || *p == '-')
        *neg = *p++ == '-';
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')
        && digit_value((unsigned char)p[2]) < 16) {
        p += 2;
        base = 16;
    } else if (base == 0) {
        base = p[0] == '0' ? 8 : 10;
    }
    for (;; p++) {
        int d = digit_value((unsigned char)*p);
        uint64_t lo, hi;
        if (d >= base)
            break;
        any = 1;
        lo = (uint64_t)(uint32_t)v * (uint32_t)base + (uint32_t)d;
        hi = (uint64_t)(uint32_t)(v >> 32) * (uint32_t)base + (lo >> 32);
        if (hi >> 32)
            *over = 1;
        v = (hi << 32) | (uint32_t)lo;
    }
    if (end)
        *end = (char *)(any ? p : s);
    return v;
}

static uint64_t to_unsigned(const char *s, char **end, int base, uint64_t max)
{
    int neg, over;
    uint64_t v = parse(s, end, base, &neg, &over);
    if (over || v > max) {
        errno = ERANGE;
        return max;
    }
    return neg ? (0 - v) & max : v;
}

/* max is the largest positive value of the signed type (2^k - 1). */
static int64_t to_signed(const char *s, char **end, int base, uint64_t max)
{
    int neg, over;
    uint64_t v = parse(s, end, base, &neg, &over);
    if (over || v > max + (uint64_t)neg) {
        errno = ERANGE;
        return neg ? -(int64_t)max - 1 : (int64_t)max;
    }
    return (int64_t)(neg ? 0 - v : v);
}

long strtol(const char *s, char **end, int base)
{
    return (long)to_signed(s, end, base, LONG_MAX);
}

unsigned long strtoul(const char *s, char **end, int base)
{
    return (unsigned long)to_unsigned(s, end, base, ULONG_MAX);
}

long long strtoll(const char *s, char **end, int base)
{
    return to_signed(s, end, base, LLONG_MAX);
}

unsigned long long strtoull(const char *s, char **end, int base)
{
    return to_unsigned(s, end, base, ULLONG_MAX);
}

intmax_t strtoimax(const char *s, char **end, int base)
{
    return strtoll(s, end, base);
}

uintmax_t strtoumax(const char *s, char **end, int base)
{
    return strtoull(s, end, base);
}

int atoi(const char *s) { return (int)strtol(s, NULL, 10); }
long atol(const char *s) { return strtol(s, NULL, 10); }
long long atoll(const char *s) { return strtoll(s, NULL, 10); }
