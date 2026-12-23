/* The inner loops of a software renderer in 16.16 fixed point: textured
 * columns and spans through a colour map, and the arithmetic around them. */
#include <stdint.h>
#include <stdio.h>

typedef int32_t fixed;
#define FRAC 16
#define UNIT (1 << FRAC)
#define W 160
#define H 100

static uint8_t screen[W * H], texture[64 * 64], cmap[32][256];
static uint8_t *rows[H];
static int columns[W];
static fixed sines[1024 + 256];

struct drawer {
    int x, y0, y1, x0, x1, y;
    fixed frac, step, u, v, du, dv;
    const uint8_t *src, *map;
};
static struct drawer dc;

fixed fmul(fixed a, fixed b)
{
    return (fixed)(((int64_t)a * b) >> FRAC);
}

static fixed fdivide(fixed a, fixed b)
{
    if ((a < 0 ? -a : a) >> 14 >= (b < 0 ? -b : b))
        return (a ^ b) < 0 ? INT32_MIN : INT32_MAX;
    return (fixed)(((int64_t)a << FRAC) / b);
}

static void column(void)
{
    int count = dc.y1 - dc.y0;
    uint8_t *dest;
    fixed frac, step;

    if (count < 0)
        return;
    dest = rows[dc.y0] + columns[dc.x];
    step = dc.step;
    frac = dc.frac + (dc.y0 - H / 2) * step;
    do {
        *dest = dc.map[dc.src[(frac >> FRAC) & 63]];
        dest += W;
        frac += step;
    } while (count--);
}

static void span(void)
{
    uint8_t *dest = rows[dc.y] + columns[dc.x0];
    int count = dc.x1 - dc.x0;
    fixed u = dc.u, v = dc.v;

    do {
        int spot = ((v >> (16 - 6)) & (63 * 64)) + ((u >> 16) & 63);
        *dest++ = dc.map[dc.src[spot]];
        u += dc.du;
        v += dc.dv;
    } while (count--);
}

static void frame(int t)
{
    fixed s = sines[t & 1023], c = sines[(t & 1023) + 256];
    int x, y;

    for (x = 0; x < W; x++) {
        fixed ray = (x - W / 2) * (UNIT / 80), depth = 3 * UNIT + fmul(s, ray);
        fixed scale = fdivide(UNIT, depth);
        int h = fmul(scale, 100 * UNIT) >> FRAC, light = depth >> 14;
        dc.x = x;
        dc.y0 = H / 2 - h;
        dc.y1 = H / 2 + h;
        if (dc.y0 < 0)
            dc.y0 = 0;
        if (dc.y1 >= H)
            dc.y1 = H - 1;
        dc.step = fdivide(32 * UNIT, h << FRAC);
        dc.frac = 32 * UNIT;
        dc.src = texture + ((fmul(ray, c) >> 10) & 63) * 64;
        dc.map = cmap[light < 0 ? 0 : light > 31 ? 31 : light];
        column();
    }
    for (y = H / 2 + 20; y < H; y++) {
        fixed dist = fdivide(40 * UNIT, (y - H / 2) << FRAC);
        dc.y = y;
        dc.x0 = 0;
        dc.x1 = W - 1;
        dc.du = fmul(dist, c) / 8;
        dc.dv = fmul(dist, s) / 8;
        dc.u = (t << FRAC) - dc.du * (W / 2);
        dc.v = (t << 15) - dc.dv * (W / 2);
        dc.src = texture;
        dc.map = cmap[(y - H / 2) >> 1];
        span();
    }
}

int main(void)
{
    uint32_t sum = 0;
    int i, j, t;
    fixed a = 0, b = UNIT;

    for (i = 0; i < H; i++)
        rows[i] = screen + i * W;
    for (i = 0; i < W; i++)
        columns[i] = i;
    for (i = 0; i < 64 * 64; i++)
        texture[i] = (uint8_t)((i >> 6) * 5 ^ (i & 63) * 3);
    for (i = 0; i < 32; i++)
        for (j = 0; j < 256; j++)
            cmap[i][j] = (uint8_t)(j * (32 - i) >> 5);
    for (i = 0; i < 1024 + 256; i++) {  /* rotation by 2*pi/1024 */
        sines[i] = a;
        a += fmul(b, 402);
        b -= fmul(a, 402);
    }
    for (t = 0; t < 20; t++) {
        frame(t * 37);
        for (i = 0; i < W * H; i += 3)
            sum = sum * 31 + screen[i];
    }
    printf("render %x\n", (unsigned)sum);
    return 0;
}
