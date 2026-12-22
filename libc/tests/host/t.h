/* Shared by the host differential tests. Everything prefixed n2d_ is ours. */
#ifndef T_H
#define T_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <errno.h>

extern int n2d_errno;
static long t_checks, t_fails;
static long t_scale = 1;
static const char *t_dir = ".";

#define CHECK(cond, ...) do { \
        t_checks++; \
        if (!(cond)) { \
            if (t_fails++ < 20) { \
                printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
                printf(__VA_ARGS__); \
                putchar('\n'); \
            } \
        } \
    } while (0)

static uint64_t t_state = 0x1234567890abcdefULL;
static inline uint64_t rnd(void)
{
    t_state ^= t_state << 13;
    t_state ^= t_state >> 7;
    t_state ^= t_state << 17;
    return t_state;
}
static inline unsigned rn(unsigned n) { return (unsigned)(rnd() % n); }

#define T_INIT() do { \
        if (argc > 1) t_scale = atol(argv[1]); \
        if (argc > 2) t_dir = argv[2]; \
    } while (0)

static inline int t_done(const char *name)
{
    printf("%-8s %8ld checks, %ld failed\n", name, t_checks, t_fails);
    return t_fails != 0;
}
#endif
