/* Loops: invariant code motion and strength reduction of array addresses. Both run on
 * the lowered IR, where address arithmetic is explicit and every value is 32 bits. */
#include <string.h>
#include "opt.h"

static struct ir_func *fn;
static struct defs du;

static int is_leaf(const struct ins *d)         /* computed where it is used, at no cost here */
{
    return d->op == IR_CONST || d->op == IR_SYM || d->op == IR_SLOT;
}

/* ---- preheaders ------------------------------------------------------- */

/* Give every loop a block that is the only way in and ends in a jump to the header. */
void make_preheaders(struct ir_func *f)
{
    struct loop *l;
    int k, made = 0;

    cfg_analyse(f);
    if (cfg.irreducible)
        return;
    for (l = cfg.loops; l; l = l->next) {
        struct block *h = l->header, *p = NULL, *last = NULL;
        struct ins *i, *j;
        int n = 0;
        for (k = 0; k < h->npreds; k++)
            if (!in_loop(h->preds[k], l)) {
                last = h->preds[k];
                n++;
            }
        if (n == 1 && last->last->op == IR_JMP)
            continue;
        p = opt_block(f, last, l->depth - 1);
        p->loop = l->parent;
        for (i = h->first; i->op == IR_PHI; i = i->next) {
            struct ir_phi *old = i->x.phi, *in = NEW(irmem, struct ir_phi), *rest;
            struct ins *q = new_ins(irmem, IR_PHI);
            rest = NEW(irmem, struct ir_phi);
            q->x.phi = in;
            q->ty = i->ty;
            q->mty = i->mty;
            q->loc = i->loc;
            in->args = NEWN(irmem, int, n);
            in->preds = NEWN(irmem, struct block *, n);
            rest->args = NEWN(irmem, int, old->n - n + 1);
            rest->preds = NEWN(irmem, struct block *, old->n - n + 1);
            for (k = 0; k < old->n; k++) {
                struct ir_phi *to = in_loop(old->preds[k], l) ? rest : in;
                to->args[to->n] = old->args[k];
                to->preds[to->n++] = old->preds[k];
            }
            i->x.phi = rest;
            if (n == 1) {
                phi_add(i, p, in->args[0]);
            } else {
                q->dst = new_vreg(f, q->ty);
                ir_append(p, q);
                phi_add(i, p, q->dst);
            }
        }
        j = new_ins(irmem, IR_JMP);
        j->t = h;
        j->loc = h->first->loc;
        ir_append(p, j);
        for (k = 0; k < h->npreds; k++)
            if (!in_loop(h->preds[k], l))
                retarget(h->preds[k], h, p);
        for (k = 0; k < h->npreds; k++)         /* for the next loop's scan */
            if (!in_loop(h->preds[k], l))
                h->preds[k] = p;
        made = 1;
    }
    if (made) {
        ir_cfg(f, irmem);
        cfg_analyse(f);
    }
}

static struct block *preheader(struct loop *l)
{
    int k;

    for (k = 0; k < l->header->npreds; k++)
        if (!in_loop(l->header->preds[k], l))
            return l->header->preds[k];
    return NULL;
}

/* ---- facts about a loop ------------------------------------------------ */

#define MAXSTORES 48

struct loop_info {
    int has_call;               /* that may touch memory or not return */
    int clobbers;               /* any call: caller-saved registers do not survive */
    int unknown;                /* too many stores to look at */
    int exits;                  /* edges out of the loop */
    struct ref stores[MAXSTORES];
    int nstores;
    int pressure;               /* values from outside that are used inside, and phis */
};
static struct loop_info info;
static int *seen;                       /* by vreg: number of the loop that counted it */
static int loop_no;

static void count_outside(int *v, void *ctx)
{
    struct loop *l = ctx;

    if (*v >= du.cap || seen[*v] == loop_no || !du.def[*v] || is_leaf(du.def[*v]) || in_loop(du.blk[*v], l))
        return;
    seen[*v] = loop_no;
    info.pressure++;
}

static void study_loop(struct loop *l, int with_stores)
{
    struct ins *i;
    int j, k, n = 0;

    loop_no++;
    memset(&info, 0, sizeof info);
    for (k = l->header->rpo; k < cfg.n && n < l->nblocks; k++) {
        if (!in_loop(cfg.rpo[k], l))
            continue;
        n++;
        for (j = ir_nsuccs(cfg.rpo[k]->last) - 1; j >= 0; j--)
            info.exits += !in_loop(ir_succ(cfg.rpo[k]->last, j), l);
        for (i = cfg.rpo[k]->first; i; i = i->next) {
            ir_uses(i, count_outside, l);
            switch (i->op) {
            case IR_PHI:
                info.pressure += cfg.rpo[k] == l->header;
                break;
            case IR_CALL:
                info.clobbers = 1;
                if (!(i->flags & INS_PURE))
                    info.has_call = 1;
                break;
            case IR_STORE: case IR_MEMCPY: case IR_MEMZERO:
                if (info.nstores == MAXSTORES || !with_stores)
                    info.unknown = 1;
                else
                    info.stores[info.nstores++] = i->op == IR_STORE
                        ? mem_ref(i->a, (uint32_t)(i->imm & 0xffffffffu), (uint32_t)mt_size(i->mty))
                        : mem_ref(i->a, 0, (uint32_t)i->imm);
                break;
            case IR_ALLOCA: case IR_STACKRESTORE:
                info.has_call = info.unknown = 1;
                break;
            default:
                break;
            }
        }
    }
}

static int limit(void)                  /* registers worth filling */
{
    return info.clobbers ? 11 : 21;
}

/* ---- invariant code motion --------------------------------------------- */

struct inv_ctx {
    struct loop *l;
    int ok;
};

static void check_invariant(int *v, void *ctx)
{
    struct inv_ctx *c = ctx;

    if (!du.blk[*v] || in_loop(du.blk[*v], c->l))
        c->ok = 0;
}

static int leaves_loop(struct block *b, struct loop *l)
{
    int k, n = ir_nsuccs(b->last);

    for (k = 0; k < n; k++)
        if (!in_loop(ir_succ(b->last, k), l))
            return 1;
    return n == 0;
}

/* Does every entry into the loop get to b, whatever happens next? Not if it can leave
 * before b, go around b for ever, or wait in an inner loop that might not end. */
static int always_reached(struct block *b, struct loop *l)
{
    int k, n = 0;

    for (k = 0; k < l->header->npreds; k++)
        if (in_loop(l->header->preds[k], l) && !dominates(b, l->header->preds[k]))
            return 0;
    for (k = l->header->rpo; k < cfg.n && n < l->nblocks; k++) {
        if (!in_loop(cfg.rpo[k], l))
            continue;
        n++;
        if (leaves_loop(cfg.rpo[k], l) && !dominates(b, cfg.rpo[k]))
            return 0;
        if (cfg.rpo[k]->loop != l && !dominates(b, cfg.rpo[k]))
            return 0;
    }
    return 1;
}

static int load_is_invariant(struct ins *i, struct block *b, struct loop *l)
{
    struct ref r;
    int k;

    if (i->flags & INS_VOLATILE)
        return 0;
    r = mem_ref(i->a, (uint32_t)(i->imm & 0xffffffffu), (uint32_t)mt_size(i->mty));
    if (info.has_call && call_may_write(&r))
        return 0;
    if (info.unknown)
        return 0;
    for (k = 0; k < info.nstores; k++)
        if (may_alias(&info.stores[k], &r))
            return 0;
    return always_valid(&r) || (!info.has_call && always_reached(b, l));
}

static int hoistable(struct ins *i, struct block *b, struct loop *l)
{
    struct inv_ctx c;

    if (i->dst < 0 || i->op == IR_PHI || i->op == IR_PARAM || is_leaf(i) || i->op == IR_STACKSAVE
        || !ir_is_pure(i) || i->dst2 >= 0)
        return 0;
    c.l = l;
    c.ok = 1;
    ir_uses(i, check_invariant, &c);
    if (!c.ok)
        return 0;
    if (i->op >= IR_EQ && i->op <= IR_LEU && du.uses[i->dst] == 1 && b->last->op == IR_BR
        && b->last->a == i->dst)
        return 0;                       /* costs nothing as part of the branch */
    return i->op != IR_LOAD || load_is_invariant(i, b, l);
}

void pass_licm(struct ir_func *f)
{
    struct loop *l;
    struct ins *i, *next;
    int k, n;

    fn = f;
    make_preheaders(f);
    if (cfg.loops)
        opt_did |= DID_LOOPS;
    if (!cfg.loops || cfg.irreducible)
        return;
    estimate_frequencies();
    find_defs(f, &du);
    mem_analyse(f, &du);
    seen = NEWN(&tmpmem, int, f->nvregs + 1);
    loop_no = 0;
    for (l = cfg.loops; l; l = l->next) {
        struct block *p = preheader(l);
        study_loop(l, 1);
        n = 0;
        for (k = l->header->rpo; k < cfg.n && n < l->nblocks; k++) {
            struct block *b = cfg.rpo[k];
            if (!in_loop(b, l))
                continue;
            n++;
            if (b->loop != l || b->freq <= p->freq)
                continue;
            for (i = b->first; i != b->last; i = next) {
                next = i->next;
                if (info.pressure >= limit() || !hoistable(i, b, l))
                    continue;
                ir_remove(b, i);
                ir_insert_before(p, p->last, i);
                du.blk[i->dst] = p;
                info.pressure++;
            }
        }
    }
}

/* ---- induction variables ----------------------------------------------- */

struct group {                          /* addresses inv + x * scale of one array */
    int inv;                            /* invariant vreg or leaf */
    int scale;
    int q, q2;                          /* the new variable and its value after the step */
    int solid;                          /* accessed in every iteration */
};
#define MAXGROUPS 8

static struct loop *cur_loop;
static struct ins *phi_x, *step;        /* x = phi(x0, x2); x2 = x + c */
static struct block *step_blk;
static uint32_t c_step;
static struct group groups[MAXGROUPS];
static int ngroups;

static int constant(int v, uint32_t *k)
{
    struct ins *d = v < du.cap ? du.def[v] : NULL;

    if (!d || d->op != IR_CONST)
        return 0;
    *k = (uint32_t)(d->imm & 0xffffffffu);
    return 1;
}

static int invariant(int v)
{
    return v < du.cap && du.blk[v] && !in_loop(du.blk[v], cur_loop);
}

/* v = x * scale or x2 * scale? Returns the scale or 0; *after: it is x2. */
static uint32_t scaled(int v, int *after)
{
    struct ins *d;
    uint32_t k = 1, c;

    if (v >= du.cap)
        return 0;
    if (v != phi_x->dst && v != step->dst) {
        d = du.def[v];
        if (!d || !in_loop(du.blk[v], cur_loop) || (d->op != IR_SHL && d->op != IR_MUL)
            || !constant(d->b, &c))
            return 0;
        k = d->op == IR_MUL ? c : c < 32 ? (uint32_t)1 << c : 0;
        v = d->a;
    }
    if (v != phi_x->dst && v != step->dst)
        return 0;
    *after = v == step->dst;
    return k;
}

/* i = invariant + scaled x? */
static int address_form(struct ins *i, int *inv, uint32_t *scale, int *after)
{
    if (i->op != IR_ADD || i->dst < 0 || i->dst >= du.cap)
        return 0;
    if (invariant(i->b) && (*scale = scaled(i->a, after)) != 0)
        *inv = i->b;
    else if (invariant(i->a) && (*scale = scaled(i->b, after)) != 0)
        *inv = i->a;
    else
        return 0;
    return !(du.def[*inv]->op == IR_CONST);
}

/* Is b the same as a plus a small constant? */
static int near_address(int a, int b, uint32_t *delta)
{
    struct ins *x = du.def[a], *y = du.def[b];

    *delta = 0;
    if (a == b)
        return 1;
    if (!x || !y || x->op != y->op || (x->op != IR_SYM && x->op != IR_SLOT) || x->sym != y->sym
        || x->slot != y->slot)
        return 0;
    *delta = (uint32_t)((y->imm - x->imm) & 0xffffffffu);
    return *delta + 1024u < 2048u;
}

static struct group *find_group(int inv, uint32_t scale, int add, uint32_t *delta)
{
    int k;

    for (k = 0; k < ngroups; k++)
        if ((uint32_t)groups[k].scale == scale && near_address(groups[k].inv, inv, delta))
            return &groups[k];
    *delta = 0;
    if (!add || ngroups == MAXGROUPS)
        return NULL;
    memset(&groups[ngroups], 0, sizeof groups[0]);
    groups[ngroups].inv = inv;
    groups[ngroups].scale = (int)scale;
    return &groups[ngroups++];
}

static int emit(struct block *b, struct ins *before, int op, int x, int y)
{
    struct ins *i = new_ins(irmem, op);

    i->ty = IT_I32;
    if (op >= IR_EQ && op <= IR_LEU)
        i->aty = IT_I32;
    i->dst = new_vreg(fn, IT_I32);
    i->a = x;
    i->b = y;
    i->loc = before->loc;
    ir_insert_before(b, before, i);
    return i->dst;
}

static int emit_const(uint32_t k)
{
    struct ins *i = new_ins(irmem, IR_CONST), *p = fn->blocks->first;

    while (p->op == IR_PARAM)
        p = p->next;
    i->ty = IT_I32;
    i->imm = k;
    i->dst = new_vreg(fn, IT_I32);
    i->loc = p->loc;
    ir_insert_before(fn->blocks, p, i);
    return i->dst;
}

/* The comparison that keeps the loop going, if t runs from x0 to its end one by one:
 * returns the value t has when the loop ends as a vreg plus *add, or -1. */
static int final_value(struct ins *cmp, int stays, int x0, uint32_t *add)
{
    int n, op = cmp->op, low, k;
    struct block *h = cur_loop->header;
    struct block *p;
    struct ins *g = NULL;
    uint32_t a, b;

    if (cmp->a == phi_x->dst || cmp->a == step->dst) {
        n = cmp->b;
        low = 1;
    } else {
        n = cmp->a;
        low = 0;
    }
    if (!invariant(n))
        return -1;
    *add = 0;
    if ((op == IR_NE && stays) || (op == IR_EQ && !stays))
        return n;
    if (!stays || op == IR_EQ || op == IR_NE)
        return -1;
    /* "Below the end" is "not at the end" only for a test that sees every value of t:
     * an iteration that goes around it would let t pass the end. */
    for (k = 0; k < h->npreds; k++)
        if (in_loop(h->preds[k], cur_loop) && !dominates(du.blk[cmp->dst], h->preds[k]))
            return -1;
    if (low && c_step > 1 && c_step < 0x10000u && constant(x0, &a) && constant(n, &b) && (op == IR_LTS || op == IR_LTU)
        && a < b && b < 0x70000000u) {
        *add = a + (b - a + c_step - 1) / c_step * c_step - b;  /* first value not below n */
        return n;
    }
    /* t < n going up, or n < t, n <= t going down; the first value must be on the way */
    if (low ? c_step != 1 : c_step != 0xffffffffu)
        return -1;
    if (op == IR_LES || op == IR_LEU)
        *add = low ? 1 : 0xffffffffu;
    if (constant(x0, &a) && constant(n, &b)) {
        if (op == IR_LTS || op == IR_LES) {
            a ^= 0x80000000u;
            b ^= 0x80000000u;
        }
        return (low ? (*add ? a <= b : a < b) : (*add ? b <= a : b < a)) ? n : -1;
    }
    /* the same test on x0 just before the loop */
    for (p = preheader(cur_loop); p && p->npreds == 1; p = p->preds[0]) {
        struct ins *t0 = p->preds[0]->last;
        if (t0->op != IR_BR)
            continue;
        g = du.def[t0->a];
        if (t0->t != p || t0->t == t0->f)
            g = NULL;
        break;
    }
    if (!g || g->op != op || (low ? g->a != x0 || g->b != n : g->b != x0 || g->a != n))
        return -1;
    return n;
}

/* Both ends are constants whose distance times scale is far below 2^32? */
static int no_wrap(int x0, int end, int scale)
{
    uint32_t a, b, d;

    if (!constant(x0, &a) || !constant(end, &b) || scale <= 0)
        return 0;
    d = b - a;
    if (d > 0x7fffffffu)
        d = 0u - d;
    return d < 0x10000000u / (uint32_t)scale;
}

struct use_ctx {
    int others;                         /* uses that need x itself */
};

static void other_use(int *v, void *ctx)
{
    struct use_ctx *c = ctx;

    if (*v == phi_x->dst || *v == step->dst)
        c->others++;
}

static void reduce(struct ins *phi)
{
    struct loop *l = cur_loop;
    struct block *p = preheader(l), *exit_blk = NULL, *b;
    struct ins *i, *next, *cmp = NULL;
    int k, n, x0 = -1, x2 = -1, end = -1, stays = 0, removable, g, after = 0, inv = -1;
    uint32_t gain = 0, cost, scale = 0, add = 0, delta;
    struct group *best = NULL;
    struct use_ctx c;

    for (k = 0; k < phi->x.phi->n; k++) {
        int v = phi->x.phi->args[k];
        if (phi->x.phi->preds[k] == p)
            x0 = v;
        else if (x2 < 0 || x2 == v)
            x2 = v;
        else
            return;
    }
    if (x0 < 0 || x2 < 0)
        return;
    step = du.def[x2];
    if (!step || step->op != IR_ADD || step->a != phi->dst || !constant(step->b, &c_step)
        || !in_loop(du.blk[x2], l) || du.blk[x2]->loop != l)
        return;
    phi_x = phi;
    step_blk = du.blk[x2];
    ngroups = 0;
    c.others = 0;
    for (b = fn->blocks; b; b = b->next)
        for (i = b->first; i; i = i->next) {
            if (i == phi || i == step)
                continue;
            if (!in_loop(b, l)) {
                ir_uses(i, other_use, &c);
                continue;
            }
            if (address_form(i, &inv, &scale, &after)) {
                struct group *gr = find_group(inv, scale, 1, &delta);
                if (gr) {
                    gain += b->freq;
                    if (!gr->solid) {   /* used as an address right here? */
                        struct ins *u;
                        for (u = i->next; u; u = u->next)
                            if ((u->op == IR_LOAD || u->op == IR_STORE) && u->a == i->dst)
                                break;
                        for (k = 0; u && k < l->header->npreds; k++)
                            if (in_loop(l->header->preds[k], l) && !dominates(b, l->header->preds[k]))
                                break;
                        gr->solid = u && k == l->header->npreds;
                    }
                    continue;
                }
            }
            if ((i->op == IR_SHL || i->op == IR_MUL) && scaled(i->dst, &after)) {
                /* counted when its users are: all of them must be addresses */
                gain += b->freq;
                continue;
            }
            if (!cmp && i->op >= IR_EQ && i->op <= IR_LEU && b->last->op == IR_BR && b->last->a == i->dst
                && i->dst < du.cap && du.uses[i->dst] == 1 && (i->a == phi->dst || i->a == x2 || i->b == phi->dst || i->b == x2)
                && in_loop(b->last->t, l) != in_loop(b->last->f, l)) {
                cmp = i;
                exit_blk = b;
                continue;
            }
            ir_uses(i, other_use, &c);
        }
    if (ngroups == 0)
        return;
    /* scaled values with users that are not in a group stay */
    for (b = fn->blocks; b; b = b->next)
        for (i = b->first; i; i = i->next) {
            if ((i->op != IR_SHL && i->op != IR_MUL) || !in_loop(b, l) || !scaled(i->dst, &after))
                continue;
            n = 0;
            {
                struct block *b2;
                struct ins *u;
                for (b2 = fn->blocks; b2 && n < du.uses[i->dst]; b2 = b2->next)
                    for (u = b2->first; u && in_loop(b2, l); u = u->next)
                        if (address_form(u, &inv, &scale, &after) && (u->a == i->dst || u->b == i->dst)
                            && find_group(inv, scale, 0, &delta))
                            n++;
            }
            if (n < du.uses[i->dst]) {
                gain -= b->freq;
                c.others++;
            }
        }
    removable = c.others == 0;
    if (removable && cmp) {
        stays = in_loop(exit_blk->last->t, l);
        end = final_value(cmp, stays, x0, &add);
        for (g = 0; g < ngroups; g++)
            if (groups[g].solid && (!best || (uint32_t)groups[g].scale < (uint32_t)best->scale))
                best = &groups[g];
        if (end < 0 || !best)
            removable = 0;
        /* The address may reach its final value before x does if the product wraps
         * around. It does not when the loop must run to the end: every address on the
         * way is accessed. */
        else if (best->scale != 1 && (info.exits != 1 || info.has_call) && !no_wrap(x0, end, best->scale + 1))
            removable = 0;
    }
    cost = (uint32_t)ngroups * step_blk->freq;
    if (removable)
        gain += step_blk->freq;
    if (gain <= cost || info.pressure + ngroups > limit() + 1)
        return;

    for (g = 0; g < ngroups; g++) {     /* q = phi(inv + x0 * scale, q + c * scale) */
        struct group *gr = &groups[g];
        struct ins *q = new_ins(irmem, IR_PHI);
        int s = emit_const((uint32_t)gr->scale), start = emit(p, p->last, IR_MUL, x0, s);
        start = emit(p, p->last, IR_ADD, start, gr->inv);
        q->ty = IT_I32;
        q->dst = gr->q = new_vreg(fn, IT_I32);
        q->loc = phi->loc;
        q->x.phi = NEW(irmem, struct ir_phi);
        gr->q2 = emit(step_blk, step, IR_ADD, gr->q, emit_const(c_step * (uint32_t)gr->scale));
        for (k = 0; k < phi->x.phi->n; k++)
            phi_add(q, phi->x.phi->preds[k], phi->x.phi->preds[k] == p ? start : gr->q2);
        ir_insert_before(l->header, phi, q);
        info.pressure++;
    }
    if (removable && cmp) {
        int s = emit_const((uint32_t)best->scale), e = end;
        if (add)
            e = emit(p, p->last, IR_ADD, e, emit_const(add));
        e = emit(p, p->last, IR_MUL, e, s);
        e = emit(p, p->last, IR_ADD, e, best->inv);
        k = cmp->a == x2 || cmp->b == x2;
        if (k && !dominates(step_blk, exit_blk))
            ice("induction variable");
        cmp->op = stays ? IR_NE : IR_EQ;
        cmp->a = k ? best->q2 : best->q;
        cmp->b = e;
        info.pressure++;
    }
    for (b = fn->blocks; b; b = b->next) {
        if (!in_loop(b, l))
            continue;
        for (i = b->first; i; i = next) {
            struct group *gr;
            next = i->next;
            if (i == step || !address_form(i, &inv, &scale, &after)
                || !(gr = find_group(inv, scale, 0, &delta)))
                continue;
            i->a = after ? gr->q2 : gr->q;
            i->op = delta ? IR_ADD : IR_COPY;
            i->b = delta ? emit_const(delta) : -1;
        }
    }
}

/* ---- induction variables in one register -------------------------------- */

static int reads(struct ins *i, int v)
{
    struct use_ctx c;
    struct ins t;

    memset(&t, 0, sizeof t);
    t.dst = v;
    phi_x = step = &t;
    c.others = 0;
    ir_uses(i, other_use, &c);
    return c.others;
}

/* x = phi(.., x2), x2 = x op k: if x is not needed after x2 is computed, both can have
 * the same register. So compute x2 after the last use of x in its block, and test
 * x2 == k + c instead of x == k at the end. */
static void settle(struct ins *phi, struct ins *d, struct block *b)
{
    struct ins *t = b->last, *c, *i, *lastx = NULL;
    uint32_t k, n;

    /* the condition may be a comparison made below for another phi of this block */
    c = t->op == IR_BR && t->a < du.cap ? du.def[t->a] : NULL;

    if (t->op == IR_BR && t->a == phi->dst && d->op == IR_ADD && constant(d->b, &k)) {
        t->a = emit(b, t, IR_NE, d->dst, emit_const(k));       /* x != 0 */
        du.uses[d->dst]++;
        c = NULL;
    }
    if (c && (c->op == IR_EQ || c->op == IR_NE) && du.blk[c->dst] == b && du.uses[c->dst] == 1
        && c->a == phi->dst && c->b != phi->dst && d->op == IR_ADD && constant(d->b, &k)
        && constant(c->b, &n)) {
        c->a = d->dst;
        c->b = emit_const(n + k);
        du.uses[d->dst]++;
        for (i = c; i && i != d; i = i->next)
            ;
        if (i) {                        /* the comparison comes first: move it down */
            ir_remove(b, c);
            ir_insert_before(b, t, c);
        }
    }
    for (i = d->next; i; i = i->next) {
        if (reads(i, phi->dst))
            lastx = i;
        if (reads(i, d->dst))
            break;
    }
    if (!lastx || lastx == i || lastx == t)
        return;
    for (; i; i = i->next)
        if (reads(i, phi->dst))
            return;
    ir_remove(b, d);
    ir_insert_before(b, lastx->next, d);
}

/* If the only uses of d are in the latch p and in what the header's phis take from it,
 * compute it there. (Uses along other edges into the header keep it where it is.) */
static void sink(struct ins *d, struct block *p, struct loop *l)
{
    struct ins *i, *first = NULL;
    int n = 0, k;

    for (i = l->header->first; i->op == IR_PHI; i = i->next)
        for (k = 0; k < i->x.phi->n; k++)
            n += i->x.phi->args[k] == d->dst && i->x.phi->preds[k] == p;
    for (i = p->first; i; i = i->next) {
        int r = i->op == IR_PHI ? 0 : reads(i, d->dst);
        if (r && !first)
            first = i;
        n += r;
    }
    if (n != du.uses[d->dst])
        return;
    ir_remove(du.blk[d->dst], d);
    ir_insert_before(p, first ? first : p->last, d);
    du.blk[d->dst] = p;
}

void pass_settle(struct ir_func *f)
{
    struct loop *l;
    struct ins *i, *d;
    int k;

    fn = f;
    cfg_analyse(f);
    if (!cfg.loops)
        return;
    find_defs(f, &du);
    for (l = cfg.loops; l; l = l->next)
        for (i = l->header->first; i->op == IR_PHI; i = i->next)
            for (k = 0; k < i->x.phi->n; k++) {
                int v = i->x.phi->args[k];
                d = v < du.cap ? du.def[v] : NULL;
                if (!d || d->op < IR_ADD || d->op > IR_SHRU || d->a != i->dst || !in_loop(du.blk[v], l))
                    continue;
                if (du.blk[v] != i->x.phi->preds[k])
                    sink(d, i->x.phi->preds[k], l);
                settle(i, d, du.blk[v]);
            }
}

void pass_ivs(struct ir_func *f)
{
    struct loop *l;
    struct ins *i, *next;

    fn = f;
    cfg_analyse(f);
    if (!cfg.loops || cfg.irreducible)
        return;
    estimate_frequencies();
    find_defs(f, &du);
    mem_analyse(f, &du);
    seen = NEWN(&tmpmem, int, f->nvregs + 1);
    loop_no = 0;
    for (l = cfg.loops; l; l = l->next) {
        struct block *p = preheader(l);
        if (l->nblocks > 60 || !p || p->last->op != IR_JMP)
            continue;
        cur_loop = l;
        study_loop(l, 0);
        for (i = l->header->first; i->op == IR_PHI; i = next) {
            next = i->next;
            if (i->dst < du.cap && i->ty == IT_I32)
                reduce(i);
        }
    }
}
