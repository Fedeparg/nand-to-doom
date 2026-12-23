#include <stdlib.h>

static unsigned int state = 1;

void srand(unsigned int seed)
{
    state = seed;
}

int rand(void)
{
    unsigned int z = (state += 0x9e3779b9U);

    z = (z ^ (z >> 16)) * 0x85ebca6bU;
    z = (z ^ (z >> 13)) * 0xc2b2ae35U;
    z ^= z >> 16;
    return (int)(z & RAND_MAX);
}
