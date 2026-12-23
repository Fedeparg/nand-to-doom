#include "multi.h"
struct vec vec_add(struct vec a, struct vec b)
{
    struct vec r = {a.x + b.x, a.y + b.y, a.z + b.z};
    return r;
}
int vec_dot(const struct vec *a, const struct vec *b) { return a->x * b->x + a->y * b->y + a->z * b->z; }
int overridden(void) { return 200; }
