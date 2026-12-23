/* Soft-float code: Mandelbrot in double, a filter in float, numeric integration. */
#include <stdio.h>

static float wave[256], out[256];

static int mandel(double cr, double ci, int limit)
{
    double zr = 0, zi = 0;
    int n;

    for (n = 0; n < limit; n++) {
        double r2 = zr * zr, i2 = zi * zi;
        if (r2 + i2 > 4.0)
            break;
        zi = 2 * zr * zi + ci;
        zr = r2 - i2 + cr;
    }
    return n;
}

static double f(double x)
{
    return 4.0 / (1.0 + x * x);
}

int main(void)
{
    int x, y, i, k;
    unsigned sum = 0;
    double s = 0, h = 1.0 / 400;
    float acc = 0;

    for (y = 0; y < 16; y++)
        for (x = 0; x < 24; x++)
            sum = sum * 3 + (unsigned)mandel(x * 0.125 - 2.25, y * 0.125 - 1.0, 40);
    printf("mandel %u\n", sum);
    for (i = 0; i < 256; i++)
        wave[i] = (float)((i * 37 % 64) - 32) / 32.0f;
    for (k = 0; k < 4; k++) {
        for (i = 2; i < 254; i++)
            out[i] = 0.0625f * (wave[i - 2] + wave[i + 2]) + 0.25f * (wave[i - 1] + wave[i + 1])
                + 0.375f * wave[i];
        for (i = 2; i < 254; i++)
            wave[i] = out[i];
    }
    for (i = 0; i < 256; i++)
        acc += wave[i] < 0 ? -wave[i] : wave[i];
    printf("filter %d\n", (int)(acc * 1000));
    for (i = 0; i < 400; i++)
        s += f((i + 0.5) * h) * h;
    printf("pi %d\n", (int)(s * 100000000));
    return 0;
}
