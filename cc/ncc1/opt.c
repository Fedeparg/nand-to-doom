/* Optimisation pipeline: which passes run, in which order, at which level.
 * -O0 runs nothing. What a pass may assume and must preserve is in cc/docs/IR.md. */
#include "opt.h"

int opt_level;
int opt_dump, opt_verify;
struct arena *irmem = &perm;          /* memory for the IR: per unit, then per function */
int opt_lowered;

struct pass {
    const char *name;
    int level;                          /* lowest -O level that runs it */
    void (*run)(struct ir_func *f);
};

/* On the IR as generated: 64-bit and floating-point values are still whole. */
static const struct pass passes[] = {
    {"cfg", 1, pass_cfg},
    {"rotate", 1, pass_rotate},
    {"cfg", 1, pass_cfg},
    {"mem2reg", 1, pass_mem2reg},
    {"value", 1, pass_value},
    {"dce", 1, pass_dce},
    {"cfg", 1, pass_cfg},
    {0, 0, 0}
};

/* After calls have been inlined at -O2, or once more anyway */
static const struct pass again[] = {
    {"mem2reg (again)", 2, pass_mem2reg},
    {"value (again)", 2, pass_value},
    {"dce (again)", 2, pass_dce},
    {"cfg (again)", 2, pass_cfg},
    {0, 0, 0}
};

/* Just before legalisation, when all inlining is done */
static const struct pass late[] = {
    {"expand 64", 2, pass_expand64},
    {0, 0, 0}
};

/* After legalisation: only 32-bit values, calls to the runtime visible. */
static const struct pass lowered[] = {
    {"value (lowered)", 1, pass_value},
    {"dce (lowered)", 1, pass_dce},
    {"cfg (lowered)", 1, pass_cfg},
    {"split slots", 2, pass_split_slots},
    {"mem2reg (lowered)", 2, pass_mem2reg},
    {"value (split)", 2, pass_value},
    {"dead stores", 2, pass_dead_stores},
    {"dce (split)", 2, pass_dce},
    {"cfg (split)", 2, pass_cfg},
    {"licm", 2, pass_licm},
    {"ivs", 2, pass_ivs},
    {"value (after loops)", 2, pass_value},
    {"dce (after loops)", 2, pass_dce},
    {"cfg (after loops)", 2, pass_cfg},
    {"settle", 1, pass_settle},
    {"bases", 1, pass_bases},
    {"frequencies", 1, pass_frequencies},
    {"out-of-ssa", 1, pass_out_of_ssa},
    {0, 0, 0}
};

static void run_passes(const struct pass *p, struct ir_func *f)
{
    for (; p->run; p++) {
        if (opt_level < p->level)
            continue;
        p->run(f);
        arena_reset(&tmpmem);
        ir_cfg(f, irmem);
        if (opt_verify)
            ir_verify(f, p->name);
    }
}

void optimize_func(struct ir_func *f)
{
    if (opt_verify)
        ir_verify(f, "after irgen");
    irmem = &perm;
    opt_lowered = 0;
    run_passes(passes, f);
    if (opt_level >= 2) {
        if (inline_calls(f) && opt_verify)
            ir_verify(f, "inline");
        arena_reset(&tmpmem);
        run_passes(again, f);
    }
}

void optimize_late(struct ir_func *f)
{
    irmem = &bemem;
    run_passes(late, f);
}

void optimize_lowered(struct ir_func *f)
{
    opt_lowered = 1;
    run_passes(lowered, f);
}

/* Whole-unit hook: all functions are in memory, callees are optimised first so that
 * they can be inlined. */
void optimize_unit(struct symbol *s)
{
    if (opt_level > 0)
        bottom_up(s, optimize_func);
    else if (opt_verify)
        for (; s; s = s->all_next)
            if (s->fn)
                ir_verify(s->fn, "after irgen");
}
