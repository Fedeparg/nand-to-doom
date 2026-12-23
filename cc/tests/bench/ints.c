/* Integer loops: CRC, sieve, matrix product, gcd, digit sums. */
#include <stdint.h>
#include <stdio.h>

static uint32_t table[256];
static unsigned char sieve[20000];
static int ma[24][24], mb[24][24], mc[24][24];

static uint32_t crc(const unsigned char *p, int n)
{
    uint32_t c = 0xffffffffu;

    while (n-- > 0)
        c = table[(c ^ *p++) & 255] ^ c >> 8;
    return ~c;
}

static int primes(int n)
{
    int i, j, count = 0;

    for (i = 0; i < n; i++)
        sieve[i] = 1;
    for (i = 2; i < n; i++) {
        if (!sieve[i])
            continue;
        count++;
        for (j = 2 * i; j < n; j += i)
            sieve[j] = 0;
    }
    return count;
}

static int product(void)
{
    int i, j, k, sum = 0;

    for (i = 0; i < 24; i++)
        for (j = 0; j < 24; j++) {
            ma[i][j] = i * 3 - j;
            mb[i][j] = i ^ (j * 5);
        }
    for (i = 0; i < 24; i++)
        for (j = 0; j < 24; j++) {
            int s = 0;
            for (k = 0; k < 24; k++)
                s += ma[i][k] * mb[k][j];
            mc[i][j] = s;
        }
    for (i = 0; i < 24; i++)
        sum += mc[i][23 - i] * (i + 1);
    return sum;
}

static unsigned gcd(unsigned a, unsigned b)
{
    while (b) {
        unsigned t = a % b;
        a = b;
        b = t;
    }
    return a;
}

static int digits(unsigned n)
{
    int s = 0;

    for (; n; n /= 10)
        s += (int)(n % 10);
    return s;
}

int main(void)
{
    uint32_t i, k, g = 0;
    int r, d = 0;

    for (i = 0; i < 256; i++) {
        uint32_t c = i;
        for (k = 0; k < 8; k++)
            c = c & 1 ? c >> 1 ^ 0xedb88320u : c >> 1;
        table[i] = c;
    }
    for (r = 0; r < 4; r++) {
        printf("primes %d\n", primes(20000 - r));
        printf("crc %x\n", (unsigned)crc(sieve, 20000));
        printf("product %d\n", product());
    }
    for (i = 1; i < 4000; i++) {
        g += gcd(i * 7919u, 360360u + i);
        d += digits(i * 1234567u) - (int)i / 7 + (int)i % 13;
    }
    printf("gcd %u digits %d\n", (unsigned)g, d);
    return 0;
}
