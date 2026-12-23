/* 64-bit integers, bit-fields, small structures, narrow types. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct pix {
    unsigned r : 5, g : 6, b : 5;
    unsigned alpha : 8, tag : 8;
};
struct vec {
    int x, y, z;
};

static uint64_t rotl(uint64_t x, int k)
{
    return x << k | x >> (64 - k);
}

static uint64_t st[2] = {0x123456789abcdefu, 0xfedcba987654321u};

static uint64_t rng(void)
{
    uint64_t a = st[0], b = st[1], r = a + b;

    b ^= a;
    st[0] = rotl(a, 24) ^ b ^ b << 16;
    st[1] = rotl(b, 37);
    return r;
}

static struct vec cross(struct vec a, struct vec b)
{
    struct vec r;

    r.x = a.y * b.z - a.z * b.y;
    r.y = a.z * b.x - a.x * b.z;
    r.z = a.x * b.y - a.y * b.x;
    return r;
}

static struct pix blend(struct pix a, struct pix b)
{
    a.r = (a.r + b.r) >> 1;
    a.g = (a.g + b.g) >> 1;
    a.b = (a.b + b.b) >> 1;
    a.alpha += b.alpha;
    return a;
}

int main(void)
{
    static int16_t samples[512];
    static struct pix img[256];
    struct vec v = {1, 2, 3}, w = {4, -5, 6};
    uint64_t h = 0, fact = 1;
    int64_t acc = 0;
    int i, k;

    for (i = 0; i < 6000; i++) {
        uint64_t x = rng();
        h = (h ^ x) * 1099511628211u;
        if ((int64_t)x < 0)
            h += x >> 17;
    }
    printf("hash %x %x\n", (unsigned)(h >> 32), (unsigned)h);
    for (i = 0; i < 512; i++)
        samples[i] = (int16_t)(i * 1237);
    for (k = 0; k < 30; k++)
        for (i = 0; i < 511; i++) {
            int s = samples[i] + (samples[i + 1] >> 1);
            samples[i] = (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
            acc += (int64_t)samples[i] * samples[i + 1];
        }
    printf("mix %x %x\n", (unsigned)((uint64_t)acc >> 32), (unsigned)acc);
    memset(img, 0x5a, sizeof img);
    for (k = 0; k < 20; k++)
        for (i = 1; i < 256; i++) {
            img[i] = blend(img[i], img[i - 1]);
            img[i].tag ^= img[i].r + (unsigned)k;
        }
    printf("pixel %u %u %u %u\n", (unsigned)img[255].r, (unsigned)img[255].g, (unsigned)img[255].alpha,
           (unsigned)img[255].tag);
    for (i = 0; i < 3000; i++) {
        v = cross(v, w);
        v.x &= 1023;
        v.y &= 1023;
        v.z = (v.z & 1023) + 1;
    }
    printf("cross %d %d %d\n", v.x, v.y, v.z);
    for (i = 1; i <= 20; i++)
        fact *= (uint64_t)i;
    for (i = 0; i < 200; i++)
        fact = fact / 7 + (uint64_t)i * 1000000007u % 1000003u;
    printf("divide %u\n", (unsigned)fact);
    return 0;
}
