/* Conversions between binary32, binary64 and 32/64-bit integers.
 * Relies on the compiler to inline: 32-bit operations, 64-bit add/subtract,
 * logic and copies. 64-bit shifts and compares may be inline or calls into
 * int64.c, which calls nothing. No float/double operation is used.
 *
 * Float-to-integer conversions that C leaves undefined (NaN, out of range)
 * saturate like the RISC-V FCVT instructions: NaN and +overflow give the
 * largest value, -overflow the smallest (0 for unsigned targets). */
#include "fp.h"

static u64 extend(u32 a)
{
    u64 sign = (u64)(a & F32_SIGN) << 32;
    u32 aa = a & ~F32_SIGN, m;
    int e;

    if (aa > F32_INF)
        return F64_QNAN;
    if (aa == F32_INF)
        return sign | F64_INF;
    if (aa == 0)
        return sign;
    m = unpack32(aa, &e);
    /* the leading one of m supplies the last unit of the exponent */
    return sign | (((u64)(u32)(e + 1023 - 127 - 1) << 52) + ((u64)m << 29));
}

static u32 truncate(u64 a)
{
    u32 sign = (u32)(a >> 32) & F32_SIGN;
    u64 aa = a & ~F64_SIGN, m;
    u32 sig;
    int e;

    if (aa > F64_INF)
        return F32_QNAN;
    if (aa == F64_INF)
        return sign | F32_INF;
    e = (int)(aa >> 52);
    if (e == 0) /* zero or far below the binary32 subnormals */
        return sign;
    m = (aa & F64_FRAC) | (F64_FRAC + 1);
    sig = (u32)(m >> 22) | (((u32)m & 0x3FFFFFu) != 0);
    return pack32(sign, e - 1023 + 127, sig);
}

/* Binary64 bits to an integer of "width" bits (32 or 64). */
static u64 fix(u64 a, int width, int is_signed)
{
    u64 aa = a & ~F64_SIGN, max, m, r;
    int neg = (int)(a >> 63);
    int e;

    max = ~(u64)0 >> (64 - width);
    if (is_signed)
        max >>= 1;
    if (aa > F64_INF)
        return max;
    e = (int)(aa >> 52) - 1023;
    if (e < 0)
        return 0;
    if (neg && !is_signed)
        return 0;
    if (e >= width - is_signed) /* includes the exact most negative value */
        return neg ? ~max : max;
    m = (aa & F64_FRAC) | (F64_FRAC + 1);
    r = e >= 52 ? m << (e - 52) : m >> (52 - e);
    return neg ? 0 - r : r;
}

/* sign and magnitude to floating point */
static u32 int_to_f32(u32 sign, u64 m)
{
    rt_dw d;
    u32 sig;
    int lz;

    if (m == 0)
        return 0;
    lz = clz64(m);
    d.w = m << lz;
    sig = (d.s.hi >> 1) | (d.s.hi & 1u) | (d.s.lo != 0);
    return pack32(sign, 127 + 63 - lz, sig);
}

static u64 int_to_f64(u64 sign, u64 m)
{
    int lz;

    if (m == 0)
        return 0;
    lz = clz64(m);
    m <<= lz;
    return pack64(sign, 1023 + 63 - lz, (m >> 1) | (m & 1u));
}

static inline u32 mag32(int a) { return a < 0 ? 0u - (u32)a : (u32)a; }
static inline u64 mag64(s64 a) { return a < 0 ? 0 - (u64)a : (u64)a; }

double __extendsfdf2(float a) { return from64(extend(bits32(a))); }
float __truncdfsf2(double a) { return from32(truncate(bits64(a))); }

int __fixsfsi(float a) { return (int)(u32)fix(extend(bits32(a)), 32, 1); }
int __fixdfsi(double a) { return (int)(u32)fix(bits64(a), 32, 1); }
long long __fixsfdi(float a) { return (s64)fix(extend(bits32(a)), 64, 1); }
long long __fixdfdi(double a) { return (s64)fix(bits64(a), 64, 1); }
u32 __fixunssfsi(float a) { return (u32)fix(extend(bits32(a)), 32, 0); }
u32 __fixunsdfsi(double a) { return (u32)fix(bits64(a), 32, 0); }
unsigned long long __fixunssfdi(float a)
{
    return fix(extend(bits32(a)), 64, 0);
}
unsigned long long __fixunsdfdi(double a) { return fix(bits64(a), 64, 0); }

float __floatsisf(int a)
{
    return from32(int_to_f32(a < 0 ? F32_SIGN : 0, mag32(a)));
}
double __floatsidf(int a)
{
    return from64(int_to_f64(a < 0 ? F64_SIGN : 0, mag32(a)));
}
float __floatdisf(long long a)
{
    return from32(int_to_f32(a < 0 ? F32_SIGN : 0, mag64(a)));
}
double __floatdidf(long long a)
{
    return from64(int_to_f64(a < 0 ? F64_SIGN : 0, mag64(a)));
}
float __floatunsisf(u32 a) { return from32(int_to_f32(0, a)); }
double __floatunsidf(u32 a) { return from64(int_to_f64(0, a)); }
float __floatundisf(unsigned long long a) { return from32(int_to_f32(0, a)); }
double __floatundidf(unsigned long long a) { return from64(int_to_f64(0, a)); }
