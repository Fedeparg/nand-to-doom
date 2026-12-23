/* libc on top of librt: floating and 64-bit arithmetic as compiled code emits it. */
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <time.h>
#include "check.h"

static int by_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

int main(void)
{
    volatile long long n = 1234567890123456789LL, m = -97;
    volatile double x = 2.0;
    double v[100], g = 1.0, sum = 0;
    lldiv_t q;
    imaxdiv_t iq;
    int i;

    q = lldiv(n, m);
    CHECK(q.quot == -12727504021891307LL && q.rem == 10);
    iq = imaxdiv(n, 1000000000);
    CHECK(iq.quot == 1234567890 && iq.rem == 123456789);
    CHECK(llabs(m) == 97 && imaxabs(n) == n);
    for (i = 0; i < 30; i++)
        g = (g + x / g) / 2;
    printf("sqrt2 %.15f\n", g);
    for (i = 1; i <= 100; i++)
        sum += 1.0 / i;
    printf("harmonic %.12g\n", sum);
    srand(1);
    for (i = 0; i < 100; i++)
        v[i] = rand() / (double)RAND_MAX - 0.5;
    qsort(v, 100, sizeof *v, by_double);
    for (i = 1; i < 100; i++)
        CHECK(v[i - 1] <= v[i]);
    CHECK(difftime((time_t)5000000000LL, 1) == 4999999999.0);
    printf("%s\n", failures ? "runtime bad" : "runtime ok");
    return failures != 0;
}
