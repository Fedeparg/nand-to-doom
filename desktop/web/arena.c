#include "arena.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK 32768

struct arena_block { struct arena_block *before; size_t used, size; double align; };

void *arena_get(struct arena *a, size_t size)
{
    struct arena_block *b = a->last;
    void *p;
    size = (size + 7) & ~(size_t)7;
    if (!b || b->size - b->used < size) {
        size_t n = size > BLOCK ? size : BLOCK;
        b = malloc(sizeof *b + n);
        if (!b) {
            fprintf(stderr, "out of memory for the document\n");
            exit(1);
        }
        b->used = 0;
        b->size = n;
        b->before = a->last;
        a->last = b;
    }
    p = (char *)(b + 1) + b->used;
    b->used += size;
    return memset(p, 0, size);
}

char *arena_text(struct arena *a, const char *s, int len)
{
    char *p = arena_get(a, (size_t)len + 1);
    memcpy(p, s, (size_t)len);
    return p;
}

void arena_free(struct arena *a)
{
    while (a->last) {
        struct arena_block *b = a->last;
        a->last = b->before;
        free(b);
    }
}
