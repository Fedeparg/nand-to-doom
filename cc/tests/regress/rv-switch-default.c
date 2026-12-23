/* Review finding 3: the cases of these switches cover every value the selector can have,
 * so the jump table has no way to the default, and the post-pass removes the default's
 * code as unreachable after registers are allocated. The removed call still had its entry
 * in the list of registers to save around calls, emission never got past that entry, and
 * no call further down the function saved or reloaded its caller-saved registers. */
#include <stdarg.h>
#include <stdio.h>

volatile unsigned vz;
static unsigned noted;

/* Variadic, so it stays a call at every level; leaves nothing in the temporaries. */
static void note(const char *what, ...)
{
    va_list ap;
    unsigned a, b, c, d, e, f;

    va_start(ap, what);
    a = va_arg(ap, unsigned);
    va_end(ap);
    b = a * 2654435761u + (unsigned char)what[0];
    c = b ^ (a >> 3);
    d = c * 31u + b;
    e = d ^ (c << 7) ^ a;
    f = e * 17u + d;
    noted = noted * 33u + a + b + c + d + e + f;
}

static unsigned one(unsigned x, unsigned y)
{
    unsigned a = x * 3u + 1u, b = y ^ 0x55u, c = x + y, d = x - y, e = x ^ (y << 3);

    switch (x & 7) {
    case 0: a += 5u; break;
    case 1: a ^= b; break;
    case 2: b += a; break;
    case 3: a -= b; break;
    case 4: c += a; break;
    case 5: d ^= c; break;
    case 6: e += d; break;
    case 7: b ^= e; break;
    default:
        note("never", a);               /* gone after register allocation */
        break;
    }
    if (y & 1)
        note("odd", b);                 /* a .. e live across this call */
    if (y & 2)
        note("two", c);
    return a * 7u + b * 5u + c * 3u + d * 11u + e;
}

/* The same with the dead default first in the code, a loop and two more switches. */
static unsigned two(unsigned x, unsigned n)
{
    unsigned s = x, t = x * 5u, u = n + 9u, i;

    for (i = 0; i < n; i++) {
        switch ((unsigned char)(s >> 3) & 3) {
        default:
            note("never", s);
            t += s;
            break;
        case 0: s += t; break;
        case 1: s ^= u; break;
        case 2: t += 3u; break;
        case 3: u ^= s; break;
        }
        if ((s & 15) == 3)
            note("three", t);
        switch (i & 1) {
        case 0: u += i; break;
        case 1: t ^= i; break;
        default: note("never", u); break;
        }
        s = s * 5u + 1u;
    }
    note("end", u);
    return s + t * 3u + u * 7u;
}

int main(void)
{
    unsigned k, sum = 0;

    for (k = 0; k < 40; k++) {
        sum = sum * 31u + one(k * 2654435761u + vz, k + vz);
        sum = sum * 31u + two(k * 40503u + vz, (k & 7) + vz);
        if (k % 8 == 7)
            printf("%u %u %u\n", k, sum, noted);
    }
    return 0;
}
