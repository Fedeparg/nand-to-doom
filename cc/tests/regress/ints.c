/* Integer types, conversions, promotions, 64-bit arithmetic. */
#include <limits.h>
#include <stdio.h>

#define SHOW(e) printf("%-34s = %lld\n", #e, (long long)(e))
#define SHOWU(e) printf("%-34s = %llu\n", #e, (unsigned long long)(e))

static signed char sc[] = {0, 1, -1, 127, -128};
static short sh[] = {0, 1, -1, 32767, -32768};
static int in[] = {0, 1, -1, 7, -7, INT_MAX, INT_MIN, 0x12345678};
static long long ll[] = {0, 1, -1, 7, -7, LLONG_MAX, LLONG_MIN, 0x123456789abcdefll, 0xffffffffll,
                         -0x100000000ll};

static void ops32(void)
{
    unsigned i, j;
    for (i = 0; i < sizeof in / sizeof *in; i++)
        for (j = 0; j < sizeof in / sizeof *in; j++) {
            int a = in[i], b = in[j];
            unsigned x = (unsigned)a, y = (unsigned)b;
            printf("%d,%d: %u %u %u %d %d %d", a, b, x + y, x - y, x * y, a & b, a | b, a ^ b);
            if (b != 0) {
                printf(" %u %u", x / y, x % y);
                if (!(a == INT_MIN && b == -1))
                    printf(" %d %d", a / b, a % b);
            }
            printf(" %d%d%d%d%d%d", a < b, a <= b, a > b, a >= b, a == b, a != b);
            printf(" %d%d%d%d", x < y, x <= y, x > y, x >= y);
            printf(" %d %u %u\n", a >> (b & 31), x >> (b & 31), x << (b & 31));
        }
}

static void ops64(void)
{
    unsigned i, j;
    for (i = 0; i < sizeof ll / sizeof *ll; i++)
        for (j = 0; j < sizeof ll / sizeof *ll; j++) {
            long long a = ll[i], b = ll[j];
            unsigned long long x = (unsigned long long)a, y = (unsigned long long)b;
            int s = (int)(b & 63);
            printf("%lld,%lld: %llu %llu %llu %lld %lld %lld", a, b, x + y, x - y, x * y, a & b, a | b,
                   a ^ b);
            if (b != 0) {
                printf(" %llu %llu", x / y, x % y);
                if (!(a == LLONG_MIN && b == -1))
                    printf(" %lld %lld", a / b, a % b);
            }
            printf(" %d%d%d%d%d%d", a < b, a <= b, a > b, a >= b, a == b, a != b);
            printf(" %d%d%d%d", x < y, x <= y, x > y, x >= y);
            printf(" %lld %llu %llu", a >> s, x >> s, x << s);
            printf(" %d %d %d\n", !a, a && b, a || b);
        }
}

static void constant_shifts(unsigned long long x, long long y)
{
#define S(k) printf("%d: %llx %llx %llx\n", k, x << k, x >> k, (unsigned long long)(y >> k));
    S(0) S(1) S(5) S(31) S(32) S(33) S(63)
}

int main(void)
{
    unsigned i;
    unsigned char uc = 200;
    unsigned short us = 65535;
    char c = (char)200;
    int k = 300;
    _Bool b;
    long long acc = 5;

    for (i = 0; i < 5; i++)
        printf("%d %u %d %u %lld %llu | %d %u %lld\n", sc[i], (unsigned)sc[i], (unsigned char)sc[i],
               (unsigned short)sc[i], (long long)sc[i], (unsigned long long)sc[i], sh[i],
               (unsigned short)sh[i], (long long)sh[i]);
    ops32();
    ops64();
    constant_shifts(0x8123456789abcdefull, -0x123456789abcdefll);

    SHOW(uc + uc); SHOW((unsigned char)(uc + uc)); SHOW((signed char)k); SHOW((char)k); SHOW(c);
    SHOW(us * us == (int)4294836225u); SHOW(-uc); SHOW(~uc); SHOW((short)(us)); SHOW(us + 1);
    uc += 100; SHOW(uc); uc -= 101; SHOW(uc); uc *= 3; SHOW(uc); uc <<= 1; SHOW(uc); uc >>= 2; SHOW(uc);
    us++; SHOW(us); us--; SHOW(us); SHOW(us--); SHOW(--us); SHOW(uc++); SHOW(++uc);
    b = 256; SHOW(b); b = 0; SHOW(b); b += 5; SHOW(b); b = 0x100000000ll != 0; SHOW(b);
    b = (_Bool)0x100000000ll; SHOW(b); b--; SHOW(b); b--; SHOW(b);
    acc += 3; acc *= 1000000007; acc <<= 9; acc /= 77; acc %= 1000003; acc ^= -1; SHOW(acc);
    acc = 1; acc <<= 40; k = 2; k += acc; SHOW(k); k = 7; k *= acc >> 38; SHOW(k);
    i = 5; i += -7; SHOWU(i); SHOW((int)i); SHOW(i > 0); SHOW(-1 < (int)i); SHOW(-1 < 1u);
    SHOW((long long)i); SHOW(-1 < 1ull); SHOW(-1ll < 1u);
    SHOWU(4294967295u + 1); SHOWU(4294967295u + 1ll); SHOWU(0xffffffff); SHOW(2147483648);
    SHOW(sizeof(0x80000000)); SHOW(sizeof 2147483648); SHOW(sizeof 1ll); SHOW(sizeof 'a');
    SHOW('\377'); SHOW('\x41'); SHOW('\0'); SHOW(L'\x1234'); SHOW('ab');
    SHOW(INT_MIN / 2); SHOW(INT_MIN % 10); SHOW(-7 / 2); SHOW(-7 % 2); SHOW(7u / 2 * 2);
    SHOW(1 ? -1 : 0u); SHOW(0 ? 1u : -1ll); SHOW((unsigned char)-1 >> 1); SHOW(-1 >> 1); SHOWU(-1u >> 1);
    return 0;
}
