#include "multi.h"
__attribute__((common)) int shared_common[8];
char big_buffer[100000];
static const char name[] = "vec";
void lib_fill(void)
{
    int i;
    for (i = 0; i < 8; i++)
        shared_common[i] = i * 11;
    big_buffer[99999] = 42;
}
const char *lib_name(void) { return name; }
