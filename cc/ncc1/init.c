/* Initialisers: brace elision, designators, and evaluation of static data. */
#include <string.h>
#include "ncc1.h"

static struct inititem **item_tail;
static struct node *pend;               /* expression parsed but not yet placed */
static uint32_t inferred_len;           /* elements given to the last open array */

static void init_object(struct type *t, uint32_t off, struct member *bf);

static struct inititem *add_item(struct type *t, uint32_t off, struct member *bf, struct node *e)
{
    struct inititem *i = NEW(&fnmem, struct inititem);

    i->type = t;
    i->off = off;
    i->bf = bf;
    i->e = e;
    *item_tail = i;
    item_tail = &i->next;
    return i;
}

static struct node *take_expr(void)
{
    struct node *e = pend;

    pend = NULL;
    return e ? e : assign_expr();
}

static int is_string_for(struct type *t, struct node *e)
{
    if (e->op != N_VAR || !e->u.sym->is_string || e->type->kind != TY_ARRAY)
        return 0;
    if (is_charish(t->base))
        return is_charish(e->type->base);
    return type_size(e->type->base) == 4 && is_integer(t->base) && type_size(t->base) == 4;
}

static void init_string(struct type *t, uint32_t off, struct node *e)
{
    uint32_t n = e->type->len;

    inferred_len = n;
    if (t->complete && n > t->len) {
        if (n - 1 > t->len)
            warn_at(e->loc, "initialiser string is too long");
        n = t->len;
    }
    if (n)
        add_item(array_of(t->base, n, 1), off, NULL, e);
}

static int at_designator(struct token *t)
{
    return t->kind == '.' || t->kind == '[';
}

/* Member of t, possibly anonymous, through which the name is reached. */
static struct member *member_through(struct type *t, struct name *n)
{
    struct member *m;
    uint32_t off;

    for (m = t->rec->members; m; m = m->next) {
        if (m->name == n)
            return m;
        if (!m->name && is_record(m->type) && find_member(m->type, n, &off))
            return m;
    }
    return NULL;
}

/* Initialise the elements of aggregate t. When not braced, stop at the end of t
 * and leave the separating comma to the caller. */
static void fill(struct type *t, uint32_t off, int braced)
{
    int is_array = t->kind == TY_ARRAY, first = 1;
    uint32_t idx = 0, max = 0, esize = is_array ? type_size(t->base) : 0;
    struct member *m = is_array ? NULL : t->rec->members;
    int open = is_array && !t->complete;

    for (;; first = 0) {
        uint32_t hi, eoff;
        struct type *et = NULL;
        struct member *bf = NULL;
        struct inititem **start = item_tail;
        int deeper = 0;

        if (!pend && (braced || first) && at_designator(&tok)) {
            if (is_array) {
                if (tok.kind != '[')
                    fatal_at(tok.loc, "member designator for an array");
                next();
                {
                    loc_t loc = tok.loc;
                    uint64_t v = const_int("array index", NULL);
                    if ((!open && v >= t->len) || v > 0x7fffffffu) {
                        error_at(loc, "array index is out of bounds");
                        v = 0;
                    }
                    idx = hi = (uint32_t)v;
                    if (accept_tok(T_ELLIPSIS)) {
                        v = const_int("array index", NULL);
                        if ((!open && v >= t->len) || v < idx) {
                            error_at(loc, "array index is out of bounds");
                            v = idx;
                        }
                        hi = (uint32_t)v;
                    }
                }
                expect(']', "']'");
            } else {
                struct name *n;
                if (tok.kind != '.')
                    fatal_at(tok.loc, "array designator for a struct or union");
                n = peek()->name;
                if (!n)
                    fatal_at(tok.loc, "expected a member name");
                m = member_through(t, n);
                if (!m)
                    fatal_at(tok.loc, "'%s' has no member named '%s'", type_str(t), n->text);
                hi = 0;
                if (m->name) {
                    next();
                    next();
                } else {
                    deeper = 1;         /* the designator applies inside m */
                }
            }
            if (!deeper) {
                if (at_designator(&tok))
                    deeper = 1;
                else
                    accept_tok('=');
            }
        } else if (!pend && braced && !is_array && tok.kind == T_IDENT && peek()->kind == ':') {
            m = member_through(t, tok.name);
            if (!m || !m->name)
                fatal_at(tok.loc, "'%s' has no member named '%s'", type_str(t), tok.name->text);
            next();
            next();
            hi = 0;
        } else {
            hi = idx;
        }

        if (is_array ? (!open && idx >= t->len) : !m) {
            warn_at(tok.loc, "excess elements in an initialiser");
            if (tok.kind == '{' && !pend) {
                int depth = 0;
                do {
                    if (tok.kind == '{')
                        depth++;
                    else if (tok.kind == '}')
                        depth--;
                    else if (tok.kind == T_EOF)
                        fatal_at(tok.loc, "unexpected end of file");
                    next();
                } while (depth);
            } else {
                take_expr();
            }
        } else {
            if (is_array) {
                et = t->base;
                eoff = off + idx * esize;
            } else {
                et = m->type;
                eoff = off + m->off;
                bf = m->is_bf ? m : NULL;
            }
            if (deeper) {
                if (et->kind != TY_ARRAY && !is_record(et))
                    fatal_at(tok.loc, "designator inside a scalar");
                fill(et, eoff, 0);
            } else {
                init_object(et, eoff, bf);
            }
            if (is_array && hi > idx) {         /* [lo ... hi]: repeat the items */
                struct inititem *a, *end, *list = *start;
                uint32_t k;
                end = NULL;
                for (k = idx + 1; k <= hi; k++) {
                    struct inititem *lim = end;
                    for (a = list; a && a != lim; a = a->next) {
                        struct inititem *c =
                            add_item(a->type, a->off + (k - idx) * esize, a->bf, a->e);
                        if (!end)
                            end = lim = c;
                    }
                }
                idx = hi;
            }
        }

        /* advance */
        if (is_array) {
            if (open || idx < t->len)
                idx++;
            if (idx > max)
                max = idx;
        } else if (m) {
            m = t->kind == TY_UNION ? NULL : m->next;
        }
        if (braced) {
            if (!accept_tok(',') || tok.kind == '}')
                break;
        } else {
            struct token *p;
            if (is_array ? (!open && idx >= t->len) : !m)
                break;
            if (tok.kind != ',')
                break;
            p = peek();
            if (p->kind == '}' || at_designator(p))
                break;
            next();
        }
    }
    inferred_len = max;
}

static void init_object1(struct type *t, uint32_t off, struct member *bf);

static void init_object(struct type *t, uint32_t off, struct member *bf)        /* as deep as the braces */
{
    nest_in(tok.loc);
    init_object1(t, off, bf);
    nest_out();
}

static void init_object1(struct type *t, uint32_t off, struct member *bf)
{
    struct node *e;

    if (!pend && tok.kind == '{') {
        next();
        if (t->kind == TY_ARRAY && tok.kind == T_STRING) {
            struct token *p = peek();
            if (p->kind == '}' || p->kind == ',') {
                e = assign_expr();
                if (is_string_for(t, e)) {
                    init_string(t, off, e);
                    accept_tok(',');
                    expect('}', "'}'");
                    return;
                }
                pend = e;
            }
        }
        if (tok.kind == '}' && !pend) {         /* empty braces */
            next();
            inferred_len = 0;
            return;
        }
        if (t->kind == TY_ARRAY || is_record(t)) {
            fill(t, off, 1);
        } else {
            init_object(t, off, bf);
            accept_tok(',');
        }
        expect('}', "'}'");
        return;
    }
    if (t->kind == TY_ARRAY) {
        if (!pend)
            pend = assign_expr();
        if (is_string_for(t, pend)) {
            e = pend;
            pend = NULL;
            init_string(t, off, e);
        } else {
            fill(t, off, 0);
        }
        return;
    }
    if (is_record(t)) {
        if (!pend)
            pend = assign_expr();
        if (is_record(pend->type) && compatible_unq(pend->type, t)) {
            e = pend;
            pend = NULL;
            add_item(unqual(t), off, NULL, e);
        } else if (pend->op == N_ERROR) {
            pend = NULL;
        } else if (!t->rec->members) {
            error_at(pend->loc, "invalid initialiser");
            pend = NULL;
        } else {
            fill(t, off, 0);
        }
        return;
    }
    e = take_expr();
    e = convert_assign(e, t, "initialisation", e->loc);
    if (e->op != N_ERROR)
        add_item(unqual(t), off, bf, e);
}

struct inititem *parse_initializer(struct type **pt, uint32_t *extra)
{
    struct type *t = *pt;
    struct inititem *head = NULL, **save_tail = item_tail;
    struct node *save_pend = pend;
    loc_t loc = tok.loc;

    *extra = 0;
    item_tail = &head;
    pend = NULL;
    if (t->kind == TY_FUNC || (!is_complete(t) && !(t->kind == TY_ARRAY && is_complete(t->base)))) {
        error_at(loc, "initialiser for an object of incomplete type");
        t = ty_int;
    }
    if (t->kind == TY_ARRAY && tok.kind != '{') {
        struct node *e = assign_expr();
        if (is_string_for(t, e))
            init_string(t, 0, e);
        else if (e->op == N_COMPLIT && compatible_unq(e->type, t)) {
            add_item(e->type, 0, NULL, e);      /* GNU: array from a compound literal */
            inferred_len = e->type->len;
        } else if (e->op != N_ERROR)
            error_at(loc, "an array needs a brace-enclosed initialiser");
    } else if (is_record(t) && tok.kind != '{') {
        struct node *e = convert_assign(assign_expr(), t, "initialisation", loc);
        if (e->op != N_ERROR)
            add_item(unqual(t), 0, NULL, e);
    } else {
        init_object(t, 0, NULL);
    }
    if (t->kind == TY_ARRAY && !t->complete) {
        struct type *c = array_of(t->base, inferred_len, 1);
        c->align = t->align;
        if (inferred_len == 0)
            c->len = 0;
        *pt = c;
    } else if (is_record(t) && t->rec->flex) {
        struct member *m = t->rec->members;
        struct inititem *i;
        uint32_t end = 0;
        while (m->next)
            m = m->next;
        for (i = head; i; i = i->next)
            if (i->off + type_size(i->type) > end)
                end = i->off + type_size(i->type);
        if (end > type_size(t)) {
            uint32_t a = type_align(t);
            *extra = ((end + a - 1) & ~(a - 1)) - type_size(t);
        }
    }
    item_tail = save_tail;
    pend = save_pend;
    return head;
}

/* ---- constant evaluation ---------------------------------------------- */

static int eval_lvalue(struct node *n, struct symbol **sym, uint64_t *val)
{
    switch (n->op) {
    case N_VAR:
        if (!n->u.sym->is_static_dur && n->u.sym->kind != SYM_FUNC)
            return 0;
        *sym = n->u.sym;
        *val = 0;
        return 1;
    case N_DEREF:
        return eval_static(n->a, sym, val);
    case N_MEMBER:
        if (!eval_lvalue(n->a, sym, val))
            return 0;
        *val += n->v.off;
        return 1;
    default:
        return 0;
    }
}

/* Value of n as symbol + number (or a plain constant: *sym = NULL). */
int eval_static(struct node *n, struct symbol **sym, uint64_t *val)
{
    struct symbol *sa, *sb;
    uint64_t a, b;

    *sym = NULL;
    switch (n->op) {
    case N_NUM:
        *val = n->val;
        return 1;
    case N_ADDR:
        return eval_lvalue(n->a, sym, val);
    case N_CAST:
        if (!is_scalar(n->type) || !is_scalar(n->a->type) || !eval_static(n->a, &sa, &a))
            return 0;
        if (sa) {
            if (n->type->kind == TY_BOOL) {
                *val = 1;
                return 1;
            }
            if (is_float(n->type) || type_size(n->type) != 4)
                return 0;
            *sym = sa;
            *val = a & 0xffffffffu;
            return 1;
        }
        *val = mk_cast(mk_num(n->a->type, a, n->loc), n->type)->val;
        return 1;
    case N_ADD: case N_SUB: case N_MUL: case N_DIV: case N_MOD: case N_AND: case N_OR: case N_XOR:
    case N_SHL: case N_SHR: case N_EQ: case N_NE: case N_LT: case N_LE: case N_GT: case N_GE: {
        struct node *r;
        if (!eval_static(n->a, &sa, &a) || !eval_static(n->b, &sb, &b))
            return 0;
        if (sa || sb) {
            if (n->op == N_ADD && !(sa && sb)) {
                *sym = sa ? sa : sb;
                *val = (a + b) & 0xffffffffu;
                return 1;
            }
            if (n->op == N_SUB && sa && !sb) {
                *sym = sa;
                *val = (a - b) & 0xffffffffu;
                return 1;
            }
            if ((n->op == N_EQ || n->op == N_NE) && !(sa && sb) && (sa ? b : a) == 0) {
                *val = n->op == N_NE;
                return 1;
            }
            if (sa != sb)
                return 0;
        }
        r = raw_binary(n->op, n->type, mk_num(n->a->type, a, n->loc), mk_num(n->b->type, b, n->loc),
                       n->loc);
        if (r->op != N_NUM)
            return 0;
        *val = r->val;
        return 1;
    }
    case N_NEG: case N_BITNOT: {
        if (!eval_static(n->a, &sa, &a) || sa)
            return 0;
        *val = mk_unary(n->op, mk_num(n->a->type, a, n->loc), n->loc)->val;
        return 1;
    }
    case N_LNOT:
        if (!eval_static(n->a, &sa, &a))
            return 0;
        *val = sa ? 0 : !const_nonzero(mk_num(n->a->type, a, n->loc));
        return 1;
    case N_LAND: case N_LOR: {
        int x;
        if (!eval_static(n->a, &sa, &a))
            return 0;
        x = sa ? 1 : const_nonzero(mk_num(n->a->type, a, n->loc));
        if (x == (n->op == N_LOR)) {
            *val = (uint64_t)x;
            return 1;
        }
        if (!eval_static(n->b, &sb, &b))
            return 0;
        *val = sb ? 1 : (uint64_t)const_nonzero(mk_num(n->b->type, b, n->loc));
        return 1;
    }
    case N_COND:
        if (!eval_static(n->a, &sa, &a))
            return 0;
        return eval_static(sa || const_nonzero(mk_num(n->a->type, a, n->loc)) ? n->b : n->c, sym, val);
    default:
        return 0;
    }
}

/* ---- static data ------------------------------------------------------ */

static void data_reserve(struct data *d, uint32_t end)
{
    if (end > d->cap) {
        uint32_t cap = d->cap ? d->cap : 16;
        while (cap < end)
            cap += cap / 2;
        d->bytes = xrealloc(d->bytes, cap);
        memset(d->bytes + d->cap, 0, cap - d->cap);
        d->cap = cap;
    }
    if (end > d->len)
        d->len = end;
}

static struct reloc *last_reloc;        /* of the object being built */

static void drop_relocs(struct data *d, uint32_t off, uint32_t size)
{
    struct reloc **p, *r;

    if (!last_reloc || last_reloc->off + 4 <= off)
        return;
    last_reloc = NULL;
    for (p = &d->relocs; (r = *p) != NULL;) {
        if (r->off < off + size && off < r->off + 4) {
            *p = r->next;
        } else {
            last_reloc = r;
            p = &r->next;
        }
    }
}

static void add_reloc(struct data *d, uint32_t off, struct symbol *s, uint32_t add)
{
    struct reloc *r = NEW(&perm, struct reloc), **p;

    r->off = off;
    r->sym = s;
    r->add = add;
    if (last_reloc && last_reloc->off < off) {
        last_reloc->next = r;
        last_reloc = r;
        return;
    }
    for (p = &d->relocs; *p && (*p)->off < off; p = &(*p)->next)
        ;
    r->next = *p;
    *p = r;
    if (!r->next)
        last_reloc = r;
}

static void put_int(struct data *d, uint32_t off, uint32_t size, uint64_t v)
{
    uint32_t i;

    if (v == 0 && off >= d->len)
        return;
    data_reserve(d, off + size);
    for (i = 0; i < size; i++)
        d->bytes[off + i] = (unsigned char)(v >> (8 * i) & 0xff);
}

static struct data *whole_object(struct node *e)        /* constant record or array value */
{
    while (e->op == N_CAST)
        e = e->a;
    if (e->op == N_COMPLIT) {
        if (!items_static(e->v.init))
            return NULL;
        {
            struct reloc *save = last_reloc;
            struct data *d = static_data(e->v.init, type_size(e->type));
            last_reloc = save;
            return d;
        }
    }
    if (e->op == N_VAR && !e->u.sym->name && !e->u.sym->is_string && e->u.sym->init)
        return e->u.sym->init;          /* file-scope compound literal */
    return NULL;
}

struct data *static_data(struct inititem *items, uint32_t size)
{
    struct data *d = NEW(&perm, struct data);
    struct inititem *i;

    (void)size;
    last_reloc = NULL;
    for (i = items; i; i = i->next) {
        uint32_t n = type_size(i->type);
        struct symbol *s;
        uint64_t v;

        if (i->type->kind == TY_ARRAY && i->e->op == N_VAR && i->e->u.sym->is_string) {
            struct data *str = i->e->u.sym->init;
            drop_relocs(d, i->off, n);
            data_reserve(d, i->off + n);
            memcpy(d->bytes + i->off, str->bytes, n < str->len ? n : str->len);
            if (n > str->len)
                memset(d->bytes + i->off + str->len, 0, n - str->len);
            continue;
        }
        if (i->type->kind == TY_ARRAY || is_record(i->type)) {
            struct data *w = whole_object(i->e);
            struct reloc *r;
            if (!w) {
                error_at(i->e->loc, "initialiser element is not constant");
                continue;
            }
            drop_relocs(d, i->off, n);
            data_reserve(d, i->off + n);
            memset(d->bytes + i->off, 0, n);
            if (w->len)
                memcpy(d->bytes + i->off, w->bytes, w->len < n ? w->len : n);
            for (r = w->relocs; r; r = r->next)
                add_reloc(d, i->off + r->off, r->sym, r->add);
            continue;
        }
        if (is_complex(i->type) && i->e->op == N_CPLX) {
            uint64_t w;
            struct symbol *s2;
            if (eval_static(i->e->a, &s, &v) && eval_static(i->e->b, &s2, &w) && !s && !s2) {
                put_int(d, i->off, n / 2, v);
                put_int(d, i->off + n / 2, n / 2, w);
                continue;
            }
        }
        if (is_complex(i->type) || !eval_static(i->e, &s, &v)) {
            error_at(i->e->loc, "initialiser element is not constant");
            continue;
        }
        if (i->bf) {
            uint64_t old = 0, mask = ~(uint64_t)0 >> (64 - i->bf->bitwidth);
            uint32_t k, u = i->bf->unit;
            if (s) {
                error_at(i->e->loc, "initialiser element is not constant");
                continue;
            }
            for (k = 0; k < u && i->off + k < d->len; k++)
                old |= (uint64_t)d->bytes[i->off + k] << (8 * k);
            old &= ~(mask << i->bf->bitoff);
            put_int(d, i->off, u, old | (v & mask) << i->bf->bitoff);
            continue;
        }
        drop_relocs(d, i->off, n);
        if (s) {
            if (n != 4) {
                error_at(i->e->loc, "initialiser element is not constant");
                continue;
            }
            put_int(d, i->off, 4, 0);
            data_reserve(d, i->off + 4);
            add_reloc(d, i->off, s, (uint32_t)(v & 0xffffffffu));
        } else {
            put_int(d, i->off, n, v);
        }
    }
    return d;
}

int items_static(struct inititem *i)
{
    struct symbol *s;
    uint64_t v;

    for (; i; i = i->next) {
        if (i->type->kind == TY_ARRAY && i->e->op == N_VAR && i->e->u.sym->is_string)
            continue;
        if (i->type->kind == TY_ARRAY || is_record(i->type)) {
            struct node *e = i->e;
            while (e->op == N_CAST)
                e = e->a;
            if (e->op != N_COMPLIT || !items_static(e->v.init))
                return 0;
            continue;
        }
        if (is_complex(i->type)) {
            struct symbol *s2;
            if (i->e->op != N_CPLX || !eval_static(i->e->a, &s, &v) || s
                || !eval_static(i->e->b, &s2, &v) || s2)
                return 0;
            continue;
        }
        if (!eval_static(i->e, &s, &v) || (s && (i->bf || type_size(i->type) != 4)))
            return 0;
    }
    return 1;
}
