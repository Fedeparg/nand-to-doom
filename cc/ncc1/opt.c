/* Optimisation pipeline. -O0 runs nothing; the pass hooks for -O1/-O2 go here.
 * What a pass may assume and must preserve is in cc/docs/IR.md. */
#include "ncc1.h"

int opt_level;
int opt_dump, opt_verify;

struct pass {
    const char *name;
    int level;                          /* lowest -O level that runs it */
    void (*run)(struct ir_func *f);
};

static const struct pass passes[] = {
    /* {"mem2reg", 1, pass_mem2reg}, ... {"out-of-ssa", 1, pass_out_of_ssa}, */
    {0, 0, 0}
};

void optimize_func(struct ir_func *f)
{
    const struct pass *p;

    if (opt_verify)
        ir_verify(f, "after irgen");
    for (p = passes; p->run; p++) {
        if (opt_level < p->level)
            continue;
        p->run(f);
        ir_cfg(f, &perm);
        if (opt_verify)
            ir_verify(f, p->name);
    }
}

/* Whole-unit hook: all functions are in memory, so inlining and removal of
 * unused statics can happen here. */
void optimize_unit(struct symbol *s)
{
    for (; s; s = s->all_next)
        if (s->fn)
            optimize_func(s->fn);
}
