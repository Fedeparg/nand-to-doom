#include <stdio.h>
#include <assert.h>

int main(void)
{
    printf("before");
    fflush(stdout);
    assert(1 + 1 == 2);
    assert(1 + 1 == 3);
    printf("after");
    return 0;
}
