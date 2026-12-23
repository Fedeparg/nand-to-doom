#include <time.h>
#include "t.h"

typedef long long ntime;
struct ntm { int sec, min, hour, mday, mon, year, wday, yday, isdst; };
struct ntm *n2d_gmtime_r(const ntime *, struct ntm *);
ntime n2d_mktime(struct ntm *);
size_t n2d_strftime(char *, size_t, const char *, const struct ntm *);
char *n2d_asctime(const struct ntm *);

static int same(const struct ntm *a, const struct tm *b)
{
    return a->sec == b->tm_sec && a->min == b->tm_min && a->hour == b->tm_hour
        && a->mday == b->tm_mday && a->mon == b->tm_mon && a->year == b->tm_year
        && a->wday == b->tm_wday && a->yday == b->tm_yday;
}

static void one(long long t)
{
    static const char *fmt = "%a %A %b %B %c|%C %d %D %e %F %g %G %h %H %I %j %m %M %n %p %r %R %S %t %T %u %U %V %w %W %x %X %y %Y %z %%";
    struct ntm n;
    struct tm g, *gp;
    time_t tt = (time_t)t;
    char a[400], b[400];
    size_t max;

    gp = gmtime_r(&tt, &g);
    CHECK(!!n2d_gmtime_r(&t, &n) == !!gp, "gmtime range %lld", t);
    if (!gp)
        return;
    CHECK(same(&n, &g), "gmtime %lld", t);
    CHECK(n2d_mktime(&n) == t, "mktime %lld", t);
    if (g.tm_year < -900 || g.tm_year > 8000)
        return;         /* %Y and %C outside four digits differ */
    max = rn(8) ? sizeof a : rn(200);
    {
        size_t r1 = n2d_strftime(a, max, fmt, &n), r2 = strftime(b, max, fmt, &g);
        CHECK(r1 == r2 && (!r1 || !strcmp(a, b)), "strftime %lld max %zu:\n %s\n %s", t, max,
              r1 ? a : "", r2 ? b : "");
    }
    CHECK(!strcmp(n2d_asctime(&n), asctime(&g)), "asctime %lld", t);
}

int main(int argc, char **argv)
{
    long it;
    T_INIT();

    one(0); one(-1); one(86399); one(86400); one(-86400); one(-86401); one(951782400);
    one(2147483647LL); one(2147483648LL); one(-2147483649LL); one(253402300799LL);
    one(-62135596800LL);
    for (it = 0; it < 30000 * t_scale; it++) {
        long long t = (long long)(rnd() % 400000000000ULL) - 30000000000LL;
        if (rn(20) == 0)
            t = (long long)rnd() >> rn(30);
        if (t > -(1LL << 55) && t < (1LL << 55))
            one(t);
        if (rn(4) == 0) {   /* mktime normalises out-of-range fields */
            struct ntm n;
            struct tm g;
            time_t r;
            memset(&g, 0, sizeof g);
            g.tm_year = (int)rn(400) - 100;
            g.tm_mon = (int)rn(100) - 50;
            g.tm_mday = (int)rn(1000) - 500;
            g.tm_hour = (int)rn(200) - 100;
            g.tm_min = (int)rn(2000) - 1000;
            g.tm_sec = (int)rn(2000000) - 1000000;
            n.sec = g.tm_sec; n.min = g.tm_min; n.hour = g.tm_hour; n.mday = g.tm_mday;
            n.mon = g.tm_mon; n.year = g.tm_year; n.wday = n.yday = n.isdst = 0;
            r = timegm(&g);
            CHECK(n2d_mktime(&n) == (ntime)r && same(&n, &g), "mktime normalise");
        }
    }
    return t_done("time");
}
