/* returns a double: needs the runtime library */
#include <time.h>

double difftime(time_t a, time_t b)
{
    return (double)(a - b);
}
