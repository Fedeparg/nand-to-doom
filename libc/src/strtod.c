/* Correctly rounded (nearest-even) string to binary floating point, using only
 * integer arithmetic on 16-bit limbs.
 *
 * A decimal number D * 10^e is turned into an integer quotient q with a few
 * more bits than the target precision, a power of two and a "sticky" flag
 * saying whether anything nonzero was dropped:
 *   e >= 0:  q = D * 10^e
 *   e <  0:  q = floor((D << s) / 5^-e), times 2^(e - s)
 * which determines the rounding exactly. */
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>

#define MAXSIG 800  /* more than any halfway case of a double needs (768) */
#define LIMBS 260

struct big {
    int n;                 /* used limbs; top limb nonzero */
    uint16_t d[LIMBS];
};

struct fmt {
    int mant;              /* mantissa bits including the hidden one */
    int emin;              /* exponent of the lowest normal mantissa bit */
    int emax;              /* largest binary exponent of a value + 1 */
    int bias;
};

static const struct fmt fmt_double = { 53, -1074, 1024, 1023 };
static const struct fmt fmt_float = { 24, -149, 128, 127 };

static void big_muladd(struct big *b, uint32_t mul, uint32_t add)
{
    uint32_t carry = add;
    int i;

    for (i = 0; i < b->n; i++) {
        uint32_t v = b->d[i] * mul + carry;
        b->d[i] = (uint16_t)v;
        carry = v >> 16;
    }
    while (carry && b->n < LIMBS) {
        b->d[b->n++] = (uint16_t)carry;
        carry >>= 16;
    }
}

/* b /= div; returns the remainder */
static uint32_t big_div(struct big *b, uint32_t div)
{
    uint32_t rem = 0;
    int i;

    for (i = b->n - 1; i >= 0; i--) {
        uint32_t v = (rem << 16) | b->d[i];
        b->d[i] = (uint16_t)(v / div);
        rem = v % div;
    }
    while (b->n && !b->d[b->n - 1])
        b->n--;
    return rem;
}

static int big_bits(const struct big *b)
{
    int bits;
    uint32_t top;

    if (!b->n)
        return 0;
    bits = (b->n - 1) * 16;
    for (top = b->d[b->n - 1]; top; top >>= 1)
        bits++;
    return bits;
}

static void big_shl(struct big *b, int s)
{
    int limbs = s / 16, bits = s % 16, i;

    if (!b->n)
        return;
    if (limbs) {
        for (i = b->n - 1; i >= 0; i--)
            b->d[i + limbs] = b->d[i];
        for (i = 0; i < limbs; i++)
            b->d[i] = 0;
        b->n += limbs;
    }
    if (bits)
        big_muladd(b, 1U << bits, 0);
}

static int big_bit(const struct big *b, int i)
{
    return (b->d[i / 16] >> (i % 16)) & 1;
}

/* Round (q + sticky) * 2^e2 into the format; returns the bit pattern without
 * sign. q is nonzero. */
static uint64_t pack(const struct big *q, int e2, int sticky, const struct fmt *f)
{
    int bits = big_bits(q);
    int top = bits + e2;           /* value is in [2^(top-1), 2^top) */
    int lsb = top - f->mant;       /* exponent of the result's lowest bit */
    int drop, i, half = 0, tiny = 0;
    uint64_t m = 0;
    uint64_t inf = (uint64_t)(2 * f->bias + 1) << (f->mant - 1);

    if (top > f->emax) {
        errno = ERANGE;
        return inf;
    }
    if (lsb < f->emin) {
        /* Underflow is judged as the hardware does, after rounding to full
         * precision: only a value that would round up to the smallest normal
         * number (mant + 1 leading ones) escapes. */
        tiny = 1;
        if (top == f->emin + f->mant - 1 && bits > f->mant) {
            for (i = bits - 1; i >= bits - f->mant - 1 && big_bit(q, i); i--)
                ;
            tiny = i >= bits - f->mant - 1;
        }
        lsb = f->emin;
    }
    drop = lsb - e2;
    for (i = bits - 1; i >= drop && i >= 0; i--)
        m = (m << 1) | (uint64_t)big_bit(q, i);
    if (drop < 0) {
        m <<= -drop;
    } else if (drop > 0) {
        if (drop - 1 < bits)
            half = big_bit(q, drop - 1);
        for (i = 0; i < drop - 1 && i < bits; i++)
            if (big_bit(q, i)) {
                sticky = 1;
                break;
            }
    }
    if (half && (sticky || (m & 1)))
        m++;
    if (tiny && (half || sticky))
        errno = ERANGE;
    if (m >> f->mant) {
        m >>= 1;
        lsb++;
    }
    if (!(m >> (f->mant - 1))) {
        return m;       /* subnormal or zero: exponent field 0 */
    }
    {
        int biased = lsb + f->mant - 1 + f->bias;
        if (biased >= 2 * f->bias + 1) {
            errno = ERANGE;
            return inf;
        }
        return ((uint64_t)biased << (f->mant - 1)) | (m & (((uint64_t)1 << (f->mant - 1)) - 1));
    }
}

static int hexval(int c)
{
    if (isdigit(c))
        return c - '0';
    c = tolower(c);
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

/* Exponent part "e+12"; consumes nothing unless a digit is present. */
static int parse_exp(const char **pp, char mark)
{
    const char *p = *pp;
    int neg = 0, e = 0;

    if (tolower((unsigned char)*p) != mark)
        return 0;
    p++;
    if (*p == '+' || *p == '-')
        neg = *p++ == '-';
    if (!isdigit((unsigned char)*p))
        return 0;
    for (; isdigit((unsigned char)*p); p++)
        if (e < 100000000)
            e = e * 10 + (*p - '0');
    *pp = p;
    return neg ? -e : e;
}

static uint64_t convert_hex(const char **pp, const struct fmt *f)
{
    struct big q;
    const char *p = *pp;
    int point = 0, sticky = 0, e2 = 0;

    q.n = 0;
    for (;; p++) {
        int v = hexval((unsigned char)*p);
        if (*p == '.' && !point) {
            point = 1;
            continue;
        }
        if (v < 0)
            break;
        if (q.n < 6) {             /* at least 80 significant bits kept */
            big_muladd(&q, 16, (uint32_t)v);
            if (point)
                e2 -= 4;
        } else {
            sticky |= v != 0;
            if (!point)
                e2 += 4;
        }
    }
    e2 += parse_exp(&p, 'p');
    *pp = p;
    return q.n ? pack(&q, e2, sticky, f) : 0;
}

static uint64_t convert_dec(const char **pp, const struct fmt *f)
{
    struct big q;
    const char *p = *pp;
    int point = 0, nsig = 0, dropped = 0, e10 = 0, sticky = 0, e2 = 0;

    q.n = 0;
    for (;; p++) {
        if (*p == '.' && !point) {
            point = 1;
            continue;
        }
        if (!isdigit((unsigned char)*p))
            break;
        if (nsig == 0 && *p == '0') {      /* leading zero */
            if (point)
                e10--;
        } else if (nsig < MAXSIG) {
            big_muladd(&q, 10, (uint32_t)(*p - '0'));
            nsig++;
            if (point)
                e10--;
        } else {
            dropped |= *p != '0';
            if (!point)
                e10++;
        }
    }
    e10 += parse_exp(&p, 'e');
    *pp = p;
    if (!q.n)
        return 0;
    if (dropped) {
        /* a trailing 1 lies strictly between the truncation and the next step */
        big_muladd(&q, 10, 1);
        nsig++;
        e10--;
    }
    if (nsig + e10 > 310) {
        errno = ERANGE;
        return (uint64_t)(2 * f->bias + 1) << (f->mant - 1);
    }
    if (nsig + e10 < -330) {
        errno = ERANGE;
        return 0;
    }
    if (e10 >= 0) {
        int k = e10;
        while (k--)
            big_muladd(&q, 10, 0);
    } else {
        int k = -e10, s;
        struct big five;
        five.n = 1;
        five.d[0] = 1;
        for (s = 0; s < k; s++)
            big_muladd(&five, 5, 0);
        s = big_bits(&five) + f->mant + 4 - big_bits(&q);
        if (s < 0)
            s = 0;
        big_shl(&q, s);
        while (k >= 6) {
            sticky |= big_div(&q, 15625) != 0;
            k -= 6;
        }
        while (k--)
            sticky |= big_div(&q, 5) != 0;
        e2 = e10 - s;
    }
    return pack(&q, e2, sticky, f);
}

static int match_word(const char *p, const char *word)
{
    for (; *word; p++, word++)
        if (tolower((unsigned char)*p) != *word)
            return 0;
    return 1;
}

/* Returns the bit pattern, sign included. */
static uint64_t parse_float(const char *s, char **end, const struct fmt *f)
{
    const char *p = s;
    uint64_t v, inf = (uint64_t)(2 * f->bias + 1) << (f->mant - 1);
    int neg = 0, width = f->mant == 53 ? 64 : 32;

    while (isspace((unsigned char)*p))
        p++;
    if (*p == '+' || *p == '-')
        neg = *p++ == '-';
    if (match_word(p, "inf")) {
        p += match_word(p, "infinity") ? 8 : 3;
        v = inf;
    } else if (match_word(p, "nan")) {
        p += 3;
        if (*p == '(') {
            const char *q = p + 1;
            while (isalnum((unsigned char)*q) || *q == '_')
                q++;
            if (*q == ')')
                p = q + 1;
        }
        v = inf | ((uint64_t)1 << (f->mant - 2));
    } else if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')
               && (hexval((unsigned char)p[2]) >= 0
                   || (p[2] == '.' && hexval((unsigned char)p[3]) >= 0))) {
        p += 2;
        v = convert_hex(&p, f);
    } else if (isdigit((unsigned char)p[0]) || (p[0] == '.' && isdigit((unsigned char)p[1]))) {
        v = convert_dec(&p, f);
    } else {
        if (end)
            *end = (char *)s;
        return 0;
    }
    if (end)
        *end = (char *)p;
    return v | ((uint64_t)neg << (width - 1));
}

double strtod(const char *s, char **end)
{
    union { uint64_t u; double d; } r;
    r.u = parse_float(s, end, &fmt_double);
    return r.d;
}

float strtof(const char *s, char **end)
{
    union { uint32_t u; float f; } r;
    r.u = (uint32_t)parse_float(s, end, &fmt_float);
    return r.f;
}

double atof(const char *s)
{
    return strtod(s, NULL);
}
