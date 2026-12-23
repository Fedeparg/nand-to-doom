#include "gfx.h"

unsigned utf8_next(const char *s, int len, int *used)
{
    const unsigned char *p = (const unsigned char *)s;
    unsigned c = p[0], min;
    int n, i;

    *used = 1;
    if (c < 0x80) return c;
    if (c >= 0xc2 && c < 0xe0) { n = 2; c &= 31; min = 0x80; }
    else if (c >= 0xe0 && c < 0xf0) { n = 3; c &= 15; min = 0x800; }
    else if (c >= 0xf0 && c < 0xf5) { n = 4; c &= 7; min = 0x10000; }
    else return 0xfffd;
    if (len < n) return 0xfffd;
    for (i = 1; i < n; i++) {
        if ((p[i] & 0xc0) != 0x80) return 0xfffd;
        c = c << 6 | (p[i] & 63u);
    }
    if (c < min || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) return 0xfffd;
    *used = n;
    return c;
}

int utf8_put(char *out, unsigned c)
{
    if (c < 0x80) {
        out[0] = (char)c;
        return 1;
    }
    if (c < 0x800) {
        out[0] = (char)(0xc0 | c >> 6);
        out[1] = (char)(0x80 | (c & 63));
        return 2;
    }
    if (c < 0x10000) {
        out[0] = (char)(0xe0 | c >> 12);
        out[1] = (char)(0x80 | (c >> 6 & 63));
        out[2] = (char)(0x80 | (c & 63));
        return 3;
    }
    out[0] = (char)(0xf0 | (c >> 18 & 7));
    out[1] = (char)(0x80 | (c >> 12 & 63));
    out[2] = (char)(0x80 | (c >> 6 & 63));
    out[3] = (char)(0x80 | (c & 63));
    return 4;
}

int utf8_prev(const char *s, int at)
{
    int i = at - 1, used;

    if (at <= 0) return 0;
    while (i > 0 && at - i < 4 && ((unsigned char)s[i] & 0xc0) == 0x80) i--;
    utf8_next(s + i, at - i, &used);
    return i + used == at ? i : at - 1;
}
