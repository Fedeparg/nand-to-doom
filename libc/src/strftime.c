#include <stdio.h>
#include <string.h>
#include "time_impl.h"

static const char *const wdays[7] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"
};
static const char *const months[12] = {
    "January", "February", "March", "April", "May", "June", "July",
    "August", "September", "October", "November", "December"
};

struct out {
    char *s;
    size_t max, len;
    int full;
};

static void put(struct out *o, const char *p, size_t n)
{
    if (o->full || n >= o->max - o->len) {
        o->full = 1;
        return;
    }
    memcpy(o->s + o->len, p, n);
    o->len += n;
}

static void num(struct out *o, const char *fmt, long long v)
{
    char buf[32];
    put(o, buf, (size_t)snprintf(buf, sizeof buf, fmt, v));
}

/* ISO 8601 week number and week-based year */
static int iso_week(const struct tm *tm, long long *year)
{
    long long y = (long long)tm->tm_year + 1900;
    int wd = (tm->tm_wday + 6) % 7;          /* Monday = 0 */
    int thu = tm->tm_yday - wd + 3;          /* yday of this week's Thursday */

    if (thu < 0) {
        y--;
        thu += 365 + __is_leap(y);
    } else if (thu >= 365 + __is_leap(y)) {
        thu -= 365 + __is_leap(y);
        y++;
    }
    *year = y;
    return thu / 7 + 1;
}

static void convert(struct out *o, char c, const struct tm *tm)
{
    long long year = (long long)tm->tm_year + 1900, iso_year;
    int r;
    int h12 = tm->tm_hour % 12 ? tm->tm_hour % 12 : 12;
    const char *wd = tm->tm_wday >= 0 && tm->tm_wday < 7 ? wdays[tm->tm_wday] : "?";
    const char *mo = tm->tm_mon >= 0 && tm->tm_mon < 12 ? months[tm->tm_mon] : "?";
    const char *sub = NULL;

    switch (c) {
    case 'a': put(o, wd, strnlen(wd, 3)); break;
    case 'A': put(o, wd, strlen(wd)); break;
    case 'b': case 'h': put(o, mo, strnlen(mo, 3)); break;
    case 'B': put(o, mo, strlen(mo)); break;
    case 'c': sub = "%a %b %e %H:%M:%S %Y"; break;
    case 'C': num(o, "%02lld", __divmod16(year, 100, &r)); break;
    case 'd': num(o, "%02lld", tm->tm_mday); break;
    case 'D': case 'x': sub = "%m/%d/%y"; break;
    case 'e': num(o, "%2lld", tm->tm_mday); break;
    case 'F': sub = "%Y-%m-%d"; break;
    case 'g': iso_week(tm, &iso_year); __divmod16(iso_year, 100, &r); num(o, "%02lld", r); break;
    case 'G': iso_week(tm, &iso_year); num(o, "%lld", iso_year); break;
    case 'H': num(o, "%02lld", tm->tm_hour); break;
    case 'I': num(o, "%02lld", h12); break;
    case 'j': num(o, "%03lld", tm->tm_yday + 1); break;
    case 'm': num(o, "%02lld", tm->tm_mon + 1); break;
    case 'M': num(o, "%02lld", tm->tm_min); break;
    case 'n': put(o, "\n", 1); break;
    case 'p': put(o, tm->tm_hour < 12 ? "AM" : "PM", 2); break;
    case 'r': sub = "%I:%M:%S %p"; break;
    case 'R': sub = "%H:%M"; break;
    case 'S': num(o, "%02lld", tm->tm_sec); break;
    case 't': put(o, "\t", 1); break;
    case 'T': case 'X': sub = "%H:%M:%S"; break;
    case 'u': num(o, "%lld", tm->tm_wday ? tm->tm_wday : 7); break;
    case 'U': num(o, "%02lld", (tm->tm_yday + 7 - tm->tm_wday) / 7); break;
    case 'V': num(o, "%02lld", iso_week(tm, &iso_year)); break;
    case 'w': num(o, "%lld", tm->tm_wday); break;
    case 'W': num(o, "%02lld", (tm->tm_yday + 7 - (tm->tm_wday + 6) % 7) / 7); break;
    case 'y': __divmod16(year, 100, &r); num(o, "%02lld", (r + 100) % 100); break;
    case 'Y': num(o, "%lld", year); break;
    case 'z': put(o, "+0000", 5); break;
    case 'Z': put(o, "UTC", 3); break;
    case '%': put(o, "%", 1); break;
    default: break;
    }
    if (sub)
        for (; *sub; sub++) {
            if (*sub == '%')
                convert(o, *++sub, tm);
            else
                put(o, sub, 1);
        }
}

size_t strftime(char *s, size_t max, const char *fmt, const struct tm *tm)
{
    struct out o;

    if (!max)
        return 0;
    o.s = s;
    o.max = max;
    o.len = 0;
    o.full = 0;
    for (; *fmt; fmt++) {
        if (*fmt == '%' && fmt[1]) {
            fmt++;
            if ((*fmt == 'E' || *fmt == 'O') && fmt[1])
                fmt++;
            convert(&o, *fmt, tm);
        } else {
            put(&o, fmt, 1);
        }
    }
    if (o.full)
        return 0;
    s[o.len] = 0;
    return o.len;
}
