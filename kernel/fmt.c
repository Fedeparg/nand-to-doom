/* printf-style formatting into a buffer. Also compiled into user/mini. */
#include "types.h"

u64 div64_32(u64 n, u32 d, u32 *rem);
int fmt_format(char *buf, u32 size, const char *fmt, const u32 *args);

struct out {
    char *buf;
    u32 size;
    u32 len;
};

static void put(struct out *o, char c)
{
    if (o->len + 1 < o->size) o->buf[o->len] = c;
    o->len++;
}

static void put_padded(struct out *o, const char *s, u32 n, u32 width, int left, char pad)
{
    u32 i;
    if (!left) for (i = n; i < width; i++) put(o, pad);
    for (i = 0; i < n; i++) put(o, s[i]);
    if (left) for (i = n; i < width; i++) put(o, ' ');
}

/* args is the array of argument words as laid out by the calling convention:
 * 64-bit values are aligned to 8 bytes. Returns the untruncated length. */
int fmt_format(char *buf, u32 size, const char *fmt, const u32 *args)
{
    struct out o;
    char tmp[24];

    o.buf = buf;
    o.size = size;
    o.len = 0;
    for (; *fmt; fmt++) {
        u32 width = 0, n = 0, base = 10;
        int left = 0, longs = 0, neg = 0;
        char pad = ' ';
        u64 v;

        if (*fmt != '%') {
            put(&o, *fmt);
            continue;
        }
        fmt++;
        if (*fmt == '-') { left = 1; fmt++; }
        if (*fmt == '0') { pad = '0'; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (u32)(*fmt++ - '0');
        while (*fmt == 'l') { longs++; fmt++; }
        switch (*fmt) {
        case 0:
            fmt--;
            continue;
        case 'c':
            tmp[0] = (char)*args++;
            put_padded(&o, tmp, 1, width, left, ' ');
            continue;
        case 's': {
            const char *s = (const char *)*args++;
            if (!s) s = "(null)";
            while (s[n]) n++;
            put_padded(&o, s, n, width, left, ' ');
            continue;
        }
        case 'd':
        case 'u':
            break;
        case 'p':
        case 'x':
            base = 16;
            break;
        default:
            put(&o, *fmt);
            continue;
        }
        if (longs >= 2) {
            if ((u32)args & 4) args++;
            v = args[0] | ((u64)args[1] << 32);
            args += 2;
            if (*fmt == 'd' && (args[-1] >> 31)) neg = 1;
        } else {
            v = *args++;
            if (*fmt == 'd' && ((u32)v >> 31)) {
                neg = 1;
                v |= (u64)0xffffffffu << 32;
            }
        }
        if (neg) v = 0 - v;
        n = sizeof tmp;
        do {
            u32 r;
            v = div64_32(v, base, &r);
            tmp[--n] = (char)(r < 10 ? '0' + r : 'a' + r - 10);
        } while (v);
        if (neg && pad == '0') {
            put(&o, '-');
            if (width) width--;
        } else if (neg) {
            tmp[--n] = '-';
        }
        put_padded(&o, tmp + n, (u32)sizeof tmp - n, width, left, pad);
    }
    if (size) buf[o.len < size ? o.len : size - 1] = 0;
    return (int)o.len;
}
