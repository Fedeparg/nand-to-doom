/* the allocator over the real brk */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <unistd.h>
#include "check.h"

int __malloc_check(void);

#define N 200

int main(void)
{
    static unsigned char *p[N];
    static size_t len[N];
    char *start = sbrk(0), *big;
    int i, k;

    srand(3);
    for (i = 0; i < 20000; i++) {
        size_t n = (size_t)(rand() % (rand() % 10 ? 300 : 20000));
        k = rand() % N;
        if (p[k]) {
            size_t j;
            for (j = 0; j < len[k] && p[k][j] == (unsigned char)k; j++)
                ;
            CHECK(j == len[k]);
        }
        if (p[k] && rand() % 2) {
            free(p[k]);
            p[k] = NULL;
            continue;
        }
        p[k] = realloc(p[k], n + 1);
        CHECK(p[k] != NULL && ((uintptr_t)p[k] & 15) == 0);
        len[k] = n;
        memset(p[k], k, n);
        if (i % 500 == 0)
            CHECK(__malloc_check() == 0);
        if (i % 3001 == 0)
            sbrk(100);      /* a second user of the break */
    }
    for (k = 0; k < N; k++)
        free(p[k]);
    CHECK(__malloc_check() == 0);
    big = malloc(16 << 20);
    CHECK(big != NULL);
    memset(big, 1, 16 << 20);
    free(big);
    CHECK((char *)sbrk(0) - start < 4 << 20);
    errno = 0;
    CHECK(malloc(0x7ff00000) == NULL && errno == ENOMEM);
    CHECK(calloc(0x10000, 0x10001) == NULL);
    CHECK(!strcmp(strcpy(malloc(8), "still ok"  + 3), "ll ok"));
    printf("%s\n", failures ? "heap bad" : "heap ok");
    return failures != 0;
}
