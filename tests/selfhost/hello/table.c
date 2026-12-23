#include "table.h"
#include <math.h>

double table_value(int i)
{
    return sqrt((double)i) + sin(i * 0.5);
}

unsigned long long factorial(unsigned n)
{
    return n < 2 ? 1 : n * factorial(n - 1);
}
