/* Optimisation pipeline: which passes run, in which order, at which level.
 * -O0 runs nothing. What a pass may assume and must preserve is in cc/docs/IR.md. */
#include "opt.h"

int opt_level;
int opt_dump, opt_verify;
struct arena *irmem = &perm;          /* memory for the IR: per unit, then per function */
int opt_lowered;
int opt_did;                            /* DID_ bits of what happened in this function */

struct pass {
    const char *name;
    int level;                          /* lowest -O level that runs it */
    void (*run)(struct ir_func *f);
    int edges;                          /* it changes the graph and leaves ir_cfg() to the driver */
    int after;                          /* if set, only useful after one of these DID_ events */
};

/* On the IR as generated: 64-bit and floating-point values are still whole. */
static const struct pass passes[] = {
    {"cfg", 1, pass_cfg, 0, 0},
    {"rotate", 1, pass_rotate, 1, 0},
    {"cfg", 1, pass_cfg, 0, 0},
    {"mem2reg", 1, pass_mem2reg, 0, 0},
    {"value", 1, pass_value, 0, 0},
    {"dce", 1, pass_dce, 0, 0},
    {"cfg", 1, pass_cfg, 0, 0},
    {0, 0, 0, 0, 0}
};

/* At -O2, when calls have been inlined. The second round of value numbering pays by itself:
 * it sees which values have a single use left. */
static const struct pass again[] = {
    {"mem2reg (again)", 2, pass_mem2reg, 0, DID_GRAPH},
    {"value (again)", 2, pass_value, 0, 0},
    {"dce (again)", 2, pass_dce, 0, 0},
    {"cfg (again)", 2, pass_cfg, 0, 0},
    {0, 0, 0, 0, 0}
};

/* Just before legalisation, when all inlining is done */
static const struct pass late[] = {
    {"expand 64", 2, pass_expand64, 1, 0},
    {0, 0, 0, 0, 0}
};

/* After legalisation: only 32-bit values, calls to the runtime visible. */
static const struct pass lowered[] = {
    {"value (lowered)", 1, pass_value, 0, 0},
    {"dce (lowered)", 1, pass_dce, 0, 0},
    {"cfg (lowered)", 1, pass_cfg, 0, 0},
    {"split slots", 2, pass_split_slots, 0, 0},
    {"mem2reg (lowered)", 2, pass_mem2reg, 0, DID_SPLIT},
    {"value (split)", 2, pass_value, 0, DID_SPLIT},
    {"dead stores", 2, pass_dead_stores, 0, 0},
    {"dce (split)", 2, pass_dce, 0, DID_SPLIT | DID_STORES},
    {"cfg (split)", 2, pass_cfg, 0, DID_SPLIT},
    {"licm", 2, pass_licm, 0, 0},
    {"ivs", 2, pass_ivs, 0, 0},
    {"value (after loops)", 2, pass_value, 0, DID_LOOPS},
    {"dce (after loops)", 2, pass_dce, 0, DID_LOOPS},
    {"cfg (after loops)", 2, pass_cfg, 0, DID_LOOPS},
    {"settle", 1, pass_settle, 0, 0},
    {"bases", 1, pass_bases, 0, 0},
    {"frequencies", 1, pass_frequencies, 0, 0},
    {"out-of-ssa", 1, pass_out_of_ssa, 1, 0},
    {0, 0, 0, 0, 0}
};

static void run_passes(const struct pass *p, struct ir_func *f)
{
    for (; p->run; p++) {
        if (opt_level < p->level || (p->after && !(opt_did & p->after)))
            continue;
        if (p->run == pass_value)
            opt_did &= ~DID_GRAPH;      /* counts from here */
        p->run(f);
        arena_reset(&tmpmem);
        if (p->edges)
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
    opt_did = 0;
    run_passes(passes, f);
    if (opt_level >= 2) {
        int inlined = inline_calls(f);
        if (inlined && opt_verify)
            ir_verify(f, "inline");
        arena_reset(&tmpmem);
        if (inlined)
            opt_did |= DID_GRAPH;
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
    opt_did = 0;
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
