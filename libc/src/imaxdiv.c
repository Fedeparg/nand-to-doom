#include <inttypes.h>

intmax_t imaxabs(intmax_t v) { return v < 0 ? -v : v; }

imaxdiv_t imaxdiv(intmax_t num, intmax_t den)
{
    imaxdiv_t r;
    r.quot = num / den;
    r.rem = num % den;
    return r;
}
