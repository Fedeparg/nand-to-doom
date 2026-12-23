#ifndef ARENA_H
#define ARENA_H
#include <stddef.h>
/* Memory that is freed all at once. */
struct arena { struct arena_block *last; };
void *arena_get(struct arena *a, size_t size);          /* zeroed; the program ends without memory */
char *arena_text(struct arena *a, const char *s, int len);      /* a copy with a NUL */
void arena_free(struct arena *a);
#endif
