#include "rt.h"

void print(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    sys_write(1, s, n);
}

void print_hex(uint32_t v)
{
    char b[9];
    int i;
    for (i = 0; i < 8; i++)
        b[i] = "0123456789abcdef"[(v >> (28 - 4 * i)) & 15];
    b[8] = 0;
    print(b);
}

void print_dec(int v)
{
    char b[16], *p = b + 15;
    unsigned u = v < 0 ? 0u - (unsigned)v : (unsigned)v;
    *p = 0;
    do {
        *--p = (char)('0' + u % 10);
        u /= 10;
    } while (u);
    if (v < 0)
        *--p = '-';
    print(p);
}
