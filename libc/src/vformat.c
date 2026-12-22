/* The printf engine. Floating conversions are exact: a double is expanded to
 * all of its decimal digits with integer arithmetic and then rounded
 * half-to-even at the requested position. No floating point operation is
 * executed anywhere in this file. */
#include <string.h>
#include <limits.h>
#include "format.h"

#define F_LEFT 1
#define F_PLUS 2
#define F_SPACE 4
#define F_ALT 8
#define F_ZERO 16

#define MAXDIG 800      /* a double has at most 767 significant digits */
#define NLIMB 200       /* base 10^4 */

enum { L_NONE, L_HH, L_H, L_L, L_LL, L_J, L_Z, L_T, L_BIGL };

static void emit(struct __sink *o, const char *p, size_t n)
{
    if (n)
        o->write(o, p, n);
    o->count += n;
}

static void fill(struct __sink *o, char c, int n)
{
    char block[32];

    if (n <= 0)
        return;
    memset(block, c, sizeof block);
    while (n > 0) {
        int k = n < (int)sizeof block ? n : (int)sizeof block;
        emit(o, block, (size_t)k);
        n -= k;
    }
}

/* Padding before a field whose total length is len: spaces, then prefix (sign,
 * 0x), then zeros. */
static void field_start(struct __sink *o, int flags, int width, int len,
                        const char *prefix, int zeros)
{
    int plen = (int)strlen(prefix);
    int pad = width - len - plen - zeros;

    if (pad > 0 && (flags & (F_ZERO | F_LEFT)) == F_ZERO) {
        zeros += pad;
        pad = 0;
    }
    if (!(flags & F_LEFT))
        fill(o, ' ', pad);
    emit(o, prefix, (size_t)plen);
    fill(o, '0', zeros);
}

static void field_end(struct __sink *o, int flags, int width, size_t start)
{
    if (flags & F_LEFT) {
        size_t used = o->count - start;
        if ((size_t)width > used)
            fill(o, ' ', width - (int)used);
    }
}

static void put_field(struct __sink *o, int flags, int width, const char *prefix,
                      int zeros, const char *body, int len)
{
    size_t start = o->count;

    field_start(o, flags, width, len, prefix, zeros);
    emit(o, body, (size_t)len);
    field_end(o, flags, width, start);
}

/* Digits of v, written backwards ending at end; returns the first one. */
static char *utoa_back(char *end, uint64_t v, unsigned base, const char *digits)
{
    while (v) {
        uint32_t r;
        if (base == 16) {
            r = (uint32_t)v & 15;
            v >>= 4;
        } else if (base == 8) {
            r = (uint32_t)v & 7;
            v >>= 3;
        } else if (v >> 32) {
            v = __udivmod16(v, 10, &r);
        } else {
            uint32_t w = (uint32_t)v;
            r = w % 10;
            v = w / 10;
        }
        *--end = digits[r];
    }
    return end;
}

static void format_int(struct __sink *o, int flags, int width, int prec,
                       uint64_t v, int neg, int is_signed, char conv)
{
    char buf[24], *p;
    const char *prefix = "";
    const char *digits = conv == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
    unsigned base = conv == 'o' ? 8 : (conv == 'x' || conv == 'X') ? 16 : 10;
    int len, zeros;

    p = utoa_back(buf + sizeof buf, v, base, digits);
    len = (int)(buf + sizeof buf - p);
    if (prec >= 0)
        flags &= ~F_ZERO;
    else
        prec = 1;
    zeros = prec > len ? prec - len : 0;
    if (conv == 'o' && (flags & F_ALT) && zeros == 0)
        zeros = 1;
    if (is_signed)
        prefix = neg ? "-" : (flags & F_PLUS) ? "+" : (flags & F_SPACE) ? " " : "";
    else if (base == 16 && (flags & F_ALT) && v)
        prefix = conv == 'X' ? "0X" : "0x";
    put_field(o, flags, width, prefix, zeros, p, len);
}

/* ---- floating point ---- */

/* All decimal digits of mant * 2^e2 (mant != 0). Returns their number; *point
 * is the number of digits before the decimal point (may be <= 0). */
static int exact_digits(uint64_t mant, int e2, char *dig, int *point)
{
    uint32_t limb[NLIMB];
    int n = 0, i, k, len = 0;

    for (i = 48; i >= 0; i -= 16) {
        uint32_t carry = (uint32_t)(mant >> i) & 0xffff;
        for (k = 0; k < n; k++) {
            uint32_t v = limb[k] * 65536U + carry;
            limb[k] = v % 10000;
            carry = v / 10000;
        }
        while (carry) {
            limb[n++] = carry % 10000;
            carry /= 10000;
        }
    }
    k = e2 < 0 ? -e2 : e2;
    while (k) {
        uint32_t mul, carry = 0;
        int step = e2 > 0 ? (k < 18 ? k : 18) : (k < 7 ? k : 7);
        if (e2 > 0) {
            mul = 1U << step;
        } else {
            mul = 1;
            for (i = 0; i < step; i++)
                mul *= 5;
        }
        k -= step;
        for (i = 0; i < n; i++) {
            uint32_t v = limb[i] * mul + carry;
            limb[i] = v % 10000;
            carry = v / 10000;
        }
        while (carry) {
            limb[n++] = carry % 10000;
            carry /= 10000;
        }
    }
    for (i = n - 1; i >= 0; i--) {
        uint32_t v = limb[i], div;
        for (div = 1000; div; div /= 10) {
            uint32_t d = v / div % 10;
            if (len || d)
                dig[len++] = (char)('0' + d);
        }
    }
    *point = e2 < 0 ? len + e2 : len;
    return len;
}

/* Keep the first `keep` digits, rounding half to even; returns the new count. */
static int round_digits(char *dig, int n, int *point, int keep)
{
    int i, up = 0;

    if (keep >= n)
        return n;
    if (keep < 0)
        return 0;
    if (dig[keep] > '5') {
        up = 1;
    } else if (dig[keep] == '5') {
        for (i = keep + 1; i < n && dig[i] == '0'; i++)
            ;
        up = i < n || (keep > 0 && ((dig[keep - 1] - '0') & 1));
    }
    n = keep;
    if (up) {
        for (i = n - 1; i >= 0 && dig[i] == '9'; i--)
            ;
        if (i < 0) {
            dig[0] = '1';
            (*point)++;
            return 1;
        }
        dig[i]++;
        n = i + 1;
    }
    return n;
}

/* Emit digit positions [from, from + count); positions outside are zeros. */
static void emit_digits(struct __sink *o, const char *dig, int n, int from, int count)
{
    int lead, mid;

    if (from < 0) {
        lead = -from < count ? -from : count;
        fill(o, '0', lead);
        from += lead;
        count -= lead;
    }
    mid = n - from;
    if (mid > count)
        mid = count;
    if (mid > 0) {
        emit(o, dig + from, (size_t)mid);
        count -= mid;
    }
    fill(o, '0', count);
}

/* "e+05": returns the length. */
static int exp_suffix(char *out, char mark, int e, int mindig)
{
    char tmp[8];
    int n = 0, k = 0;
    unsigned v = e < 0 ? (unsigned)-e : (unsigned)e;

    out[n++] = mark;
    out[n++] = e < 0 ? '-' : '+';
    do {
        tmp[k++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (k < mindig)
        tmp[k++] = '0';
    while (k)
        out[n++] = tmp[--k];
    return n;
}

static void format_hexfloat(struct __sink *o, int flags, int width, int prec,
                            uint64_t bits, char conv, const char *sign)
{
    int bexp = (int)(bits >> 52) & 0x7ff;
    uint64_t frac = bits & (((uint64_t)1 << 52) - 1);
    int lead = bexp != 0, e = bexp ? bexp - 1023 : (frac ? -1022 : 0);
    const char *hex = conv == 'A' ? "0123456789ABCDEF" : "0123456789abcdef";
    char prefix[4], digits[13], suffix[8];
    int nd = 13, i, slen, len, point, extra = 0;
    size_t start = o->count;

    if (prec >= 0 && prec < 13) {
        int drop = 4 * (13 - prec);
        uint64_t whole = ((uint64_t)lead << 52) | frac;
        uint64_t rest = whole & (((uint64_t)1 << drop) - 1);
        uint64_t half = (uint64_t)1 << (drop - 1);
        whole >>= drop;
        if (rest > half || (rest == half && (whole & 1)))
            whole++;
        lead = (int)(whole >> (4 * prec));
        frac = (whole << drop) & (((uint64_t)1 << 52) - 1);
        nd = prec;
    } else if (prec < 0) {
        while (nd && !((frac >> (4 * (13 - nd))) & 15))
            nd--;
    } else {
        extra = prec - 13;
    }
    for (i = 0; i < nd; i++)
        digits[i] = hex[(frac >> (48 - 4 * i)) & 15];
    slen = exp_suffix(suffix, conv == 'A' ? 'P' : 'p', e, 1);
    point = nd + extra > 0 || (flags & F_ALT);
    len = 1 + point + nd + extra + slen;
    i = 0;
    while (sign[i]) {
        prefix[i] = sign[i];
        i++;
    }
    prefix[i++] = '0';
    prefix[i++] = conv == 'A' ? 'X' : 'x';
    prefix[i] = 0;
    field_start(o, flags, width, len, prefix, 0);
    emit(o, &hex[lead], 1);
    if (point)
        emit(o, ".", 1);
    emit(o, digits, (size_t)nd);
    fill(o, '0', extra);
    emit(o, suffix, (size_t)slen);
    field_end(o, flags, width, start);
}

static void format_float(struct __sink *o, int flags, int width, int prec,
                         uint64_t bits, char conv)
{
    int upper = conv >= 'A' && conv <= 'Z';
    int bexp = (int)(bits >> 52) & 0x7ff;
    uint64_t frac = bits & (((uint64_t)1 << 52) - 1);
    const char *sign = (bits >> 63) ? "-" : (flags & F_PLUS) ? "+" : (flags & F_SPACE) ? " " : "";
    char dig[MAXDIG + 4], suffix[8];
    int n, point, style, slen = 0, len, dot, x, intlen;
    size_t start = o->count;

    if (bexp == 0x7ff) {
        const char *s = frac ? (upper ? "NAN" : "nan") : (upper ? "INF" : "inf");
        put_field(o, flags & ~F_ZERO, width, sign, 0, s, 3);
        return;
    }
    if (conv == 'a' || conv == 'A') {
        format_hexfloat(o, flags, width, prec, bits, conv, sign);
        return;
    }
    if (prec < 0)
        prec = 6;
    else if (prec > INT_MAX - 1100)
        prec = INT_MAX - 1100;      /* the field lengths below must fit */
    style = conv | 32;
    if (bexp == 0 && frac == 0) {
        dig[0] = '0';
        n = 1;
        point = 1;
    } else {
        if (bexp)
            frac |= (uint64_t)1 << 52;
        else
            bexp = 1;
        n = exact_digits(frac, bexp - 1075, dig, &point);
    }

    if (style == 'g') {
        int sigs = prec ? prec : 1;
        n = round_digits(dig, n, &point, sigs);
        x = point - 1;
        if (!(flags & F_ALT)) {
            while (n > 1 && dig[n - 1] == '0')
                n--;
        }
        if (x >= -4 && x < sigs) {
            style = 'f';
            prec = (flags & F_ALT) ? sigs - 1 - x : (n > point ? n - point : 0);
        } else {
            style = 'e';
            prec = (flags & F_ALT) ? sigs - 1 : n - 1;
        }
    } else if (style == 'f') {
        /* keep = point + prec, without overflow for huge precisions */
        int keep = prec > n - point ? n : point + prec;
        n = round_digits(dig, n, &point, keep);
        if (!n) {
            dig[0] = '0';
            n = 1;
            point = 1;
        }
    } else {
        n = round_digits(dig, n, &point, prec >= n ? n : prec + 1);
    }

    dot = prec > 0 || (flags & F_ALT);
    if (style == 'f') {
        intlen = point > 0 ? point : 1;
        len = intlen + dot + prec;
    } else {
        slen = exp_suffix(suffix, upper ? 'E' : 'e', point - 1, 2);
        len = 1 + dot + prec + slen;
    }
    field_start(o, flags, width, len, sign, 0);
    if (style == 'f') {
        if (point > 0)
            emit_digits(o, dig, n, 0, point);
        else
            fill(o, '0', 1);
        if (dot)
            emit(o, ".", 1);
        emit_digits(o, dig, n, point, prec);
    } else {
        emit_digits(o, dig, n, 0, 1);
        if (dot)
            emit(o, ".", 1);
        emit_digits(o, dig, n, 1, prec);
        emit(o, suffix, (size_t)slen);
    }
    field_end(o, flags, width, start);
}

/* ---- the format string ---- */

static int parse_num(const char **pp)
{
    const char *p = *pp;
    int v = 0;

    for (; *p >= '0' && *p <= '9'; p++)
        v = v > (INT_MAX - 9) / 10 ? INT_MAX : v * 10 + (*p - '0');
    *pp = p;
    return v;
}

int __vformat(struct __sink *o, const char *fmt, va_list args)
{
    va_list ap;

    va_copy(ap, args);
    while (*fmt) {
        const char *lit = fmt;
        int flags = 0, width = 0, prec = -1, len = L_NONE;
        char c;

        while (*fmt && *fmt != '%')
            fmt++;
        emit(o, lit, (size_t)(fmt - lit));
        if (!*fmt)
            break;
        lit = fmt++;
        for (;; fmt++) {
            if (*fmt == '-')
                flags |= F_LEFT;
            else if (*fmt == '+')
                flags |= F_PLUS;
            else if (*fmt == ' ')
                flags |= F_SPACE;
            else if (*fmt == '#')
                flags |= F_ALT;
            else if (*fmt == '0')
                flags |= F_ZERO;
            else
                break;
        }
        if (*fmt == '*') {
            fmt++;
            width = va_arg(ap, int);
            if (width < 0) {
                flags |= F_LEFT;
                width = width == INT_MIN ? INT_MAX : -width;
            }
        } else {
            width = parse_num(&fmt);
        }
        if (*fmt == '.') {
            fmt++;
            if (*fmt == '*') {
                fmt++;
                prec = va_arg(ap, int);
                if (prec < 0)
                    prec = -1;
            } else {
                prec = parse_num(&fmt);
            }
        }
        switch (*fmt) {
        case 'h':
            len = L_H;
            if (*++fmt == 'h') {
                len = L_HH;
                fmt++;
            }
            break;
        case 'l':
            len = L_L;
            if (*++fmt == 'l') {
                len = L_LL;
                fmt++;
            }
            break;
        case 'j': len = L_J; fmt++; break;
        case 'z': len = L_Z; fmt++; break;
        case 't': len = L_T; fmt++; break;
        case 'L': len = L_BIGL; fmt++; break;
        default: break;
        }
        c = *fmt;
        if (c)
            fmt++;
        switch (c) {
        case 'd':
        case 'i': {
            long long v;
            switch (len) {
            case L_HH: v = (signed char)va_arg(ap, int); break;
            case L_H: v = (short)va_arg(ap, int); break;
            case L_L: v = va_arg(ap, long); break;
            case L_LL: case L_J: v = va_arg(ap, long long); break;
            case L_Z: case L_T: v = va_arg(ap, ptrdiff_t); break;
            default: v = va_arg(ap, int); break;
            }
            format_int(o, flags, width, prec,
                       v < 0 ? 0 - (uint64_t)v : (uint64_t)v, v < 0, 1, c);
            break;
        }
        case 'u':
        case 'o':
        case 'x':
        case 'X': {
            unsigned long long v;
            switch (len) {
            case L_HH: v = (unsigned char)va_arg(ap, unsigned); break;
            case L_H: v = (unsigned short)va_arg(ap, unsigned); break;
            case L_L: v = va_arg(ap, unsigned long); break;
            case L_LL: case L_J: v = va_arg(ap, unsigned long long); break;
            case L_Z: case L_T: v = va_arg(ap, size_t); break;
            default: v = va_arg(ap, unsigned); break;
            }
            format_int(o, flags, width, prec, v, 0, 0, c);
            break;
        }
        case 'c': {
            char ch = (char)va_arg(ap, int);
            put_field(o, flags & ~F_ZERO, width, "", 0, &ch, 1);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            int n;
            if (!s)
                s = "(null)";
            n = (int)(prec < 0 ? strlen(s) : strnlen(s, (size_t)prec));
            put_field(o, flags & ~F_ZERO, width, "", 0, s, n);
            break;
        }
        case 'p': {
            uintptr_t v = (uintptr_t)va_arg(ap, void *);
            if (v)
                format_int(o, flags | F_ALT, width, prec, v, 0, 0, 'x');
            else
                put_field(o, flags & ~F_ZERO, width, "", 0, "(nil)", 5);
            break;
        }
        case 'f': case 'F': case 'e': case 'E':
        case 'g': case 'G': case 'a': case 'A': {
            /* long double is double in this ABI */
            union { double d; uint64_t u; } v;
            v.d = va_arg(ap, double);
            format_float(o, flags, width, prec, v.u, c);
            break;
        }
        case 'n':
            switch (len) {
            case L_HH: *va_arg(ap, signed char *) = (signed char)o->count; break;
            case L_H: *va_arg(ap, short *) = (short)o->count; break;
            case L_L: *va_arg(ap, long *) = (long)o->count; break;
            case L_LL: case L_J: *va_arg(ap, long long *) = (long long)o->count; break;
            case L_Z: case L_T: *va_arg(ap, ptrdiff_t *) = (ptrdiff_t)o->count; break;
            default: *va_arg(ap, int *) = (int)o->count; break;
            }
            break;
        case '%':
            emit(o, "%", 1);
            break;
        default:
            emit(o, lit, (size_t)(fmt - lit));
            break;
        }
    }
    va_end(ap);
    return o->count > INT_MAX ? -1 : (int)o->count;
}
