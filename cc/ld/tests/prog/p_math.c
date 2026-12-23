/* 64-bit and floating point arithmetic: pulls members out of libgcc.a. */
#include "rt.h"

volatile long long va = 0x123456789abcdefLL, vb = -98765432;
volatile double vd = 3.141592653589793;
volatile float vf = 1.5f;

int main(void)
{
    long long a = va, b = vb;
    unsigned long long u = (unsigned long long)a;
    double d = vd;
    int i;
    printk("%l %l %l %l\n", a * b, a / b, a % b, u / 12345u);
    printk("%l %l\n", u << 13, (long long)b >> 3);
    for (i = 0; i < 20; i++)
        d = d * 1.25 + vf / (i + 1);
    printk("%d %d %l\n", (int)d, (int)(d * 1000.0) % 1000, (long long)(d * 1e6));
    return (int)(a % 97);
}
