/* IEEE-754 binary32/binary64 arithmetic on bit patterns, round to nearest even.
 * Used to fold constants without depending on the host's floating point. */
#include <string.h>
#include "ncc1.h"

enum { ZERO, NORMAL, INF, NAN_ };

/* NORMAL: value = sig * 2^(exp - 63) with bit 63 of sig set. */
struct unp {
    int cls, sign, exp;
    uint64_t sig;
};

static const struct {
    int mant, bias, emax;       /* explicit mantissa bits, bias, all-ones exponent */
    uint64_t nan;
} fmts[2] = {
    {23, 127, 255, 0x7fc00000u},
    {52, 1023, 2047, 0x7ff8000000000000u}
};

static uint64_t sign_bit(int f)
{
    return (uint64_t)1 << (f == FP32 ? 31 : 63);
}

static struct unp unpack(int f, uint64_t v)
{
    struct unp u;
    int mant = fmts[f].mant;
    uint64_t frac = v & (((uint64_t)1 << mant) - 1);
    int e = (int)(v >> mant) & fmts[f].emax;

    u.sign = (v & sign_bit(f)) != 0;
    u.exp = 0;
    u.sig = 0;
    if (e == fmts[f].emax) {
        u.cls = frac ? NAN_ : INF;
    } else if (e == 0 && frac == 0) {
        u.cls = ZERO;
    } else {
        u.cls = NORMAL;
        if (e == 0)
            e = 1;
        else
            frac |= (uint64_t)1 << mant;
        u.sig = frac << (63 - mant);
        u.exp = e - fmts[f].bias;
        while (!(u.sig >> 63)) {
            u.sig <<= 1;
            u.exp--;
        }
    }
    return u;
}

static uint64_t inf(int f, int sign)
{
    return (uint64_t)fmts[f].emax << fmts[f].mant | (sign ? sign_bit(f) : 0);
}

/* sig: any non-zero value, sig * 2^(exp - 63); sticky: bits were lost below it. */
static uint64_t round_pack(int f, int sign, int exp, uint64_t sig, int sticky)
{
    int mant = fmts[f].mant, drop, e;
    uint64_t m, rest, half;

    if (sig == 0)
        return sign ? sign_bit(f) : 0;
    while (!(sig >> 63)) {
        sig <<= 1;
        exp--;
    }
    drop = 63 - mant;
    e = exp + fmts[f].bias;
    if (e <= 0) {                       /* subnormal */
        drop += 1 - e;
        e = 0;
        if (drop > 64) {
            return sign ? sign_bit(f) : 0;
        }
    }
    if (drop == 64) {
        m = 0;
        rest = sig;
        half = (uint64_t)1 << 63;
    } else {
        m = sig >> drop;
        rest = sig & (((uint64_t)1 << drop) - 1);
        half = (uint64_t)1 << (drop - 1);
    }
    if (rest > half || (rest == half && (sticky || (m & 1))))
        m++;
    /* m carries its hidden bit, which adds one to the exponent field */
    if (e > 0)
        m += (uint64_t)(e - 1) << mant;
    if (m >= (uint64_t)fmts[f].emax << mant)
        return inf(f, sign);
    return m | (sign ? sign_bit(f) : 0);
}

uint64_t fp_neg(int f, uint64_t a)
{
    return a ^ sign_bit(f);
}

int fp_iszero(int f, uint64_t a)
{
    return (a & ~sign_bit(f)) == 0;
}

uint64_t fp_add(int f, uint64_t a, uint64_t b)
{
    struct unp x = unpack(f, a), y = unpack(f, b), t;
    int d, sticky = 0;

    if (x.cls == NAN_ || y.cls == NAN_)
        return fmts[f].nan;
    if (x.cls == INF)
        return y.cls == INF && x.sign != y.sign ? fmts[f].nan : a;
    if (y.cls == INF)
        return b;
    if (x.cls == ZERO)
        return y.cls == ZERO && x.sign != y.sign ? 0 : b;
    if (y.cls == ZERO)
        return a;
    if (x.exp < y.exp || (x.exp == y.exp && x.sig < y.sig)) {
        t = x;
        x = y;
        y = t;
    }
    d = x.exp - y.exp;
    x.sig >>= 2;
    y.sig >>= 2;
    if (d > 62) {
        y.sig = 1;
    } else if (d > 0) {
        sticky = (y.sig & (((uint64_t)1 << d) - 1)) != 0;
        y.sig = y.sig >> d | (uint64_t)sticky;
    }
    if (x.sign == y.sign)
        x.sig += y.sig;
    else
        x.sig -= y.sig;
    if (x.sig == 0)
        return 0;
    return round_pack(f, x.sign, x.exp + 2, x.sig, 0);
}

uint64_t fp_sub(int f, uint64_t a, uint64_t b)
{
    return fp_add(f, a, fp_neg(f, b));
}

static uint64_t mul64(uint64_t a, uint64_t b, uint64_t *lo)
{
    uint64_t al = a & 0xffffffffu, ah = a >> 32, bl = b & 0xffffffffu, bh = b >> 32;
    uint64_t ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    uint64_t mid = (ll >> 32) + (lh & 0xffffffffu) + (hl & 0xffffffffu);

    *lo = mid << 32 | (ll & 0xffffffffu);
    return hh + (lh >> 32) + (hl >> 32) + (mid >> 32);
}

uint64_t fp_mul(int f, uint64_t a, uint64_t b)
{
    struct unp x = unpack(f, a), y = unpack(f, b);
    int sign = x.sign ^ y.sign;
    uint64_t hi, lo;

    if (x.cls == NAN_ || y.cls == NAN_)
        return fmts[f].nan;
    if (x.cls == INF || y.cls == INF)
        return x.cls == ZERO || y.cls == ZERO ? fmts[f].nan : inf(f, sign);
    if (x.cls == ZERO || y.cls == ZERO)
        return sign ? sign_bit(f) : 0;
    hi = mul64(x.sig, y.sig, &lo);
    return round_pack(f, sign, x.exp + y.exp + 1, hi, lo != 0);
}

uint64_t fp_div(int f, uint64_t a, uint64_t b)
{
    struct unp x = unpack(f, a), y = unpack(f, b);
    int sign = x.sign ^ y.sign, i, exp;
    uint64_t q = 0, r;

    if (x.cls == NAN_ || y.cls == NAN_)
        return fmts[f].nan;
    if (x.cls == INF)
        return y.cls == INF ? fmts[f].nan : inf(f, sign);
    if (y.cls == INF)
        return sign ? sign_bit(f) : 0;
    if (y.cls == ZERO)
        return x.cls == ZERO ? fmts[f].nan : inf(f, sign);
    if (x.cls == ZERO)
        return sign ? sign_bit(f) : 0;
    exp = x.exp - y.exp;
    r = x.sig;
    for (i = 0; i < 64; i++) {          /* one quotient bit per step, first has weight 2^0 */
        int top = 0;
        if (i > 0) {
            top = (int)(r >> 63);
            r <<= 1;
        }
        q <<= 1;
        if (top || r >= y.sig) {
            r -= y.sig;
            q |= 1;
        }
    }
    return round_pack(f, sign, exp, q, r != 0);
}

int fp_cmp(int f, uint64_t a, uint64_t b)
{
    struct unp x = unpack(f, a), y = unpack(f, b);
    uint64_t ma = a & ~sign_bit(f), mb = b & ~sign_bit(f);

    if (x.cls == NAN_ || y.cls == NAN_)
        return 2;
    if (x.cls == ZERO && y.cls == ZERO)
        return 0;
    if (x.sign != y.sign)
        return x.sign ? -1 : 1;
    if (ma == mb)
        return 0;
    return (ma < mb) == !x.sign ? -1 : 1;
}

uint64_t fp_conv(int from, int to, uint64_t a)
{
    struct unp x;

    if (from == to)
        return a;
    x = unpack(from, a);
    switch (x.cls) {
    case ZERO: return x.sign ? sign_bit(to) : 0;
    case INF: return inf(to, x.sign);
    case NAN_: return fmts[to].nan | (x.sign ? sign_bit(to) : 0);
    default: return round_pack(to, x.sign, x.exp, x.sig, 0);
    }
}

uint64_t fp_from_int(int f, uint64_t v, int is_signed)
{
    int sign = is_signed && (v >> 63);

    if (sign)
        v = 0 - v;
    if (v == 0)
        return 0;
    return round_pack(f, sign, 63, v, 0);
}

/* Truncates; out-of-range values saturate and NaN gives the maximum, like RISC-V FCVT
 * and libc/rt. */
uint64_t fp_to_int(int f, uint64_t a, int is_signed, int bits)
{
    struct unp x = unpack(f, a);
    uint64_t max = ~(uint64_t)0 >> (64 - bits), v;

    if (is_signed)
        max = max >> 1;
    if (x.cls == ZERO)
        return 0;
    if (x.cls == NAN_)
        return max;
    if (x.cls == INF || x.exp > 63)
        v = ~(uint64_t)0;
    else if (x.exp < 0)
        v = 0;
    else
        v = x.sig >> (63 - x.exp);
    if (x.sign) {
        if (!is_signed)
            return 0;
        if (v > max + 1)
            v = max + 1;
        return 0 - v;
    }
    return v > max ? max : v;
}

/* ---- literals --------------------------------------------------------- */

#define LIMBS 160                       /* 5120 bits */
#define MAX_DIGITS 800

struct big {
    int n;
    uint32_t v[LIMBS];
};

static void big_muladd(struct big *b, uint32_t m, uint32_t add)
{
    uint64_t c = add;
    int i;

    for (i = 0; i < b->n; i++) {
        c += (uint64_t)b->v[i] * m;
        b->v[i] = (uint32_t)(c & 0xffffffffu);
        c >>= 32;
    }
    if (c) {
        if (b->n >= LIMBS)
            ice("floating literal");
        b->v[b->n++] = (uint32_t)c;
    }
}

static int big_bits(const struct big *b)
{
    int n = b->n * 32;
    uint32_t top;

    if (b->n == 0)
        return 0;
    for (top = b->v[b->n - 1]; !(top >> 31); top <<= 1)
        n--;
    return n;
}

static void big_shl(struct big *b, int k)
{
    int w = k / 32, s = k % 32, i;

    if (b->n == 0 || k == 0)
        return;
    if (b->n + w + 1 > LIMBS)
        ice("floating literal");
    b->v[b->n] = 0;
    for (i = b->n; i >= 0; i--) {
        uint32_t x = b->v[i] << s;
        if (s && i > 0)
            x |= b->v[i - 1] >> (32 - s);
        b->v[i + w] = x;
    }
    for (i = 0; i < w; i++)
        b->v[i] = 0;
    b->n += w + 1;
    while (b->n > 0 && b->v[b->n - 1] == 0)
        b->n--;
}

static int big_cmp(const struct big *a, const struct big *b)
{
    int i;

    if (a->n != b->n)
        return a->n < b->n ? -1 : 1;
    for (i = a->n - 1; i >= 0; i--)
        if (a->v[i] != b->v[i])
            return a->v[i] < b->v[i] ? -1 : 1;
    return 0;
}

static void big_sub(struct big *a, const struct big *b)     /* a >= b */
{
    uint32_t borrow = 0;
    int i;

    for (i = 0; i < a->n; i++) {
        uint32_t y = i < b->n ? b->v[i] : 0;
        uint32_t x = a->v[i], d = x - y, r = d - borrow;
        borrow = (uint32_t)((x < y) | (d < borrow));
        a->v[i] = r;
    }
    while (a->n > 0 && a->v[a->n - 1] == 0)
        a->n--;
}

/* The top 64 bits of num/den, correctly rounded into format f. */
static uint64_t big_ratio(int f, struct big *num, struct big *den)
{
    int exp = big_bits(num) - big_bits(den), i;
    uint64_t q = 0;

    /* scale so that 1/2 < num/den < 2 */
    if (exp >= 0)
        big_shl(den, exp);
    else
        big_shl(num, -exp);
    for (i = 0; i < 64; i++) {
        q <<= 1;
        if (big_cmp(num, den) >= 0) {
            big_sub(num, den);
            q |= 1;
        }
        big_shl(num, 1);
    }
    return round_pack(f, 0, exp, q, num->n != 0);
}

static int read_exp(const char **ps, int *ok)
{
    const char *s = *ps;
    int neg = 0, e = 0;

    if (*s == '+' || *s == '-')
        neg = *s++ == '-';
    if (*s < '0' || *s > '9')
        *ok = 0;
    for (; *s >= '0' && *s <= '9'; s++)
        if (e < 100000)
            e = e * 10 + (*s - '0');
    *ps = s;
    return neg ? -e : e;
}

static int hexdigit(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static uint64_t parse_hex(int f, const char *s, int *ok)
{
    uint64_t sig = 0;
    int sticky = 0, exp = 0, dot = 0, any = 0;

    for (;; s++) {
        int d = hexdigit(*s);
        if (*s == '.' && !dot) {
            dot = 1;
            continue;
        }
        if (d < 0)
            break;
        any = 1;
        if (sig >> 60) {
            sticky |= d != 0;
            if (!dot)
                exp += 4;
        } else {
            sig = sig << 4 | (uint64_t)d;
            if (dot)
                exp -= 4;
        }
    }
    if (!any || (*s != 'p' && *s != 'P')) {
        *ok = 0;
        return 0;
    }
    s++;
    exp += read_exp(&s, ok);
    if (*s)
        *ok = 0;
    return round_pack(f, 0, exp + 63, sig, sticky);
}

uint64_t fp_parse(int f, const char *s, int *ok)
{
    static struct big num, den;         /* large: keep off the stack */
    int digits = 0, exp = 0, dot = 0, any = 0, lost = 0, i;

    *ok = 1;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        return parse_hex(f, s + 2, ok);
    num.n = 0;
    for (;; s++) {
        if (*s == '.' && !dot) {
            dot = 1;
            continue;
        }
        if (*s < '0' || *s > '9')
            break;
        any = 1;
        if (digits >= MAX_DIGITS) {
            lost |= *s != '0';
            if (!dot)
                exp++;
            continue;
        }
        if (digits > 0 || *s != '0') {
            big_muladd(&num, 10, (uint32_t)(*s - '0'));
            digits++;
        }
        if (dot)
            exp--;
    }
    if (!any)
        *ok = 0;
    if (*s == 'e' || *s == 'E') {
        s++;
        exp += read_exp(&s, ok);
    }
    if (*s)
        *ok = 0;
    if (num.n == 0)
        return 0;
    if (lost) {                         /* any digit beyond the kept ones: just above */
        big_muladd(&num, 10, 1);
        exp--;
    }
    if (digits + exp > 400)
        return inf(f, 0);
    if (digits + exp < -400)
        return 0;
    den.n = 1;
    den.v[0] = 1;
    for (i = 0; i < exp; i++)
        big_muladd(&num, 10, 0);
    for (i = 0; i > exp; i--)
        big_muladd(&den, 10, 0);
    return big_ratio(f, &num, &den);
}
