/* C types: construction, properties, conversions, compatibility. */
#include <string.h>
#include "ncc1.h"

struct type *ty_void, *ty_bool, *ty_char, *ty_schar, *ty_uchar, *ty_short, *ty_ushort, *ty_int,
    *ty_uint, *ty_long, *ty_ulong, *ty_llong, *ty_ullong, *ty_float, *ty_double, *ty_ldouble,
    *ty_voidp;

static const struct {
    const char *name;
    uint8_t size, uns;
} basic[TY_NKINDS] = {
    {"void", 1, 0}, {"_Bool", 1, 1}, {"char", 1, 1}, {"signed char", 1, 0},
    {"unsigned char", 1, 1}, {"short", 2, 0}, {"unsigned short", 2, 1}, {"int", 4, 0},
    {"unsigned int", 4, 1}, {"long", 4, 0}, {"unsigned long", 4, 1}, {"long long", 8, 0},
    {"unsigned long long", 8, 1}, {"float", 4, 0}, {"double", 8, 0}, {"long double", 8, 0},
    {"enum", 4, 1}, {"pointer", 4, 1}, {"array", 0, 0}, {"function", 1, 0}, {"struct", 0, 0},
    {"union", 0, 0}, {"_Complex", 0, 0}
};

struct type *new_type(int kind)
{
    struct type *t = NEW(&perm, struct type);

    t->kind = (uint8_t)kind;
    t->unqual = t;
    t->align = basic[kind].size;
    t->complete = 1;
    return t;
}

void types_init(void)
{
    ty_void = new_type(TY_VOID);
    ty_bool = new_type(TY_BOOL);
    ty_char = new_type(TY_CHAR);
    ty_schar = new_type(TY_SCHAR);
    ty_uchar = new_type(TY_UCHAR);
    ty_short = new_type(TY_SHORT);
    ty_ushort = new_type(TY_USHORT);
    ty_int = new_type(TY_INT);
    ty_uint = new_type(TY_UINT);
    ty_long = new_type(TY_LONG);
    ty_ulong = new_type(TY_ULONG);
    ty_llong = new_type(TY_LLONG);
    ty_ullong = new_type(TY_ULLONG);
    ty_float = new_type(TY_FLOAT);
    ty_double = new_type(TY_DOUBLE);
    ty_ldouble = new_type(TY_LDOUBLE);
    ty_voidp = ptr_to(ty_void);
}

struct type *ptr_to(struct type *t)
{
    struct type *p = t->ptr_cache;

    if (!p) {
        p = new_type(TY_PTR);
        p->base = t;
        t->ptr_cache = p;
    }
    return p;
}

struct type *array_of(struct type *t, uint32_t len, int complete)
{
    struct type *a = new_type(TY_ARRAY);

    a->base = t;
    a->len = len;
    a->complete = (uint8_t)complete;
    return a;
}

struct type *func_type(struct type *ret, struct param *params, int variadic, int oldstyle)
{
    struct type *f = new_type(TY_FUNC);

    f->base = ret;
    f->params = params;
    f->variadic = (uint8_t)variadic;
    f->oldstyle = (uint8_t)oldstyle;
    return f;
}

struct type *qualify(struct type *t, int quals)
{
    struct type *q;

    if (t->kind == TY_ARRAY) {          /* 6.7.3p8: applies to the element */
        struct type *e = qualify(t->base, quals);
        if (e == t->base)
            return t;
        q = NEW(&perm, struct type);
        *q = *t;
        q->unqual = q;
        q->ptr_cache = NULL;
        q->base = e;
        return q;
    }
    if ((t->quals | quals) == t->quals || t->kind == TY_FUNC)
        return t;
    q = NEW(&perm, struct type);
    *q = *t;
    q->ptr_cache = NULL;
    q->quals = (uint8_t)(t->quals | quals);
    return q;
}

struct type *unqual(struct type *t)
{
    return t->unqual;
}

struct type *int_kind(struct type *t)
{
    t = t->unqual;
    return t->kind == TY_ENUM ? t->base : t;
}

uint32_t type_size(struct type *t)
{
    switch (t->kind) {
    case TY_ARRAY:
        return t->len * type_size(t->base);
    case TY_STRUCT: case TY_UNION: case TY_COMPLEX:
        return t->rec->size;
    default:
        return basic[t->kind].size;
    }
}

uint32_t type_align(struct type *t)
{
    uint32_t a;

    switch (t->kind) {
    case TY_ARRAY:
        a = type_align(t->base);
        return t->align > a ? t->align : a;
    case TY_STRUCT: case TY_UNION: case TY_COMPLEX:
        a = t->rec->align;
        return t->align > a ? t->align : a;
    default:
        return t->align;
    }
}

/* Arrays and records of a word or more get word alignment. Nothing in C asks for it, but
 * GCC does so too, and code that reads a char array as words would trap otherwise. */
uint32_t object_align(struct type *t)
{
    uint32_t a = type_align(t);

    return a < 4 && (t->kind == TY_ARRAY || is_record(t)) && type_size(t) >= 4 ? 4 : a;
}

int is_complete(struct type *t)
{
    switch (t->kind) {
    case TY_VOID:
        return 0;
    case TY_ARRAY:
        return (t->complete || t->is_vla) && is_complete(t->base);
    case TY_STRUCT: case TY_UNION:
        return t->rec->complete;
    default:
        return 1;
    }
}

int is_integer(struct type *t)
{
    return (t->kind >= TY_BOOL && t->kind <= TY_ULLONG) || t->kind == TY_ENUM;
}

int is_float(struct type *t)
{
    return t->kind >= TY_FLOAT && t->kind <= TY_LDOUBLE;
}

int is_arith(struct type *t)
{
    return is_integer(t) || is_float(t);
}

int is_scalar(struct type *t)
{
    return is_arith(t) || t->kind == TY_PTR;
}

int is_unsigned(struct type *t)
{
    return basic[int_kind(t)->kind].uns;
}

int is_record(struct type *t)
{
    return t->kind == TY_STRUCT || t->kind == TY_UNION;
}

int is_vla(struct type *t)
{
    for (; t->kind == TY_ARRAY; t = t->base)
        if (t->is_vla)
            return 1;
    return 0;
}

int is_vm(struct type *t)
{
    for (;;) {
        if (t->kind == TY_ARRAY) {
            if (t->is_vla)
                return 1;
        } else if (t->kind != TY_PTR && t->kind != TY_FUNC) {
            return 0;
        }
        t = t->base;
    }
}

int is_charish(struct type *t)
{
    return t->kind == TY_CHAR || t->kind == TY_SCHAR || t->kind == TY_UCHAR;
}

struct type *promote(struct type *t)
{
    t = int_kind(t);
    if (t->kind < TY_INT && t->kind >= TY_BOOL)
        return ty_int;
    return t;
}

/* GCC gives values of bit-fields wider than int their exact width: arithmetic wraps
 * there. (6.3.1.1 leaves types other than _Bool and int to the implementation.) */
struct type *bf_type(int uns, int width)
{
    static struct type *made[2][64];

    if (!made[uns][width]) {
        struct type *t = new_type(uns ? TY_ULLONG : TY_LLONG);
        t->prec = (uint8_t)width;
        made[uns][width] = t;
    }
    return made[uns][width];
}

struct type *usual_arith(struct type *a, struct type *b)
{
    a = int_kind(a);
    b = int_kind(b);
    if (a->kind == TY_LDOUBLE || b->kind == TY_LDOUBLE)
        return ty_ldouble;
    if (a->kind == TY_DOUBLE || b->kind == TY_DOUBLE)
        return ty_double;
    if (a->kind == TY_FLOAT || b->kind == TY_FLOAT)
        return ty_float;
    a = promote(a);
    b = promote(b);
    if (a->prec || b->prec) {
        int pa = a->prec ? a->prec : a->kind >= TY_LLONG ? 64 : 32;
        int pb = b->prec ? b->prec : b->kind >= TY_LLONG ? 64 : 32;
        if (pa == pb)
            return is_unsigned(a) ? a : b;
        return pa > pb ? a : b;
    }
    if (a->kind < b->kind) {
        struct type *t = a;
        a = b;
        b = t;
    }
    /* a has the higher rank, or equal rank and is the unsigned one; the kinds
     * are ordered int < uint < long < ulong < llong < ullong. */
    if (a->kind == TY_LONG && b->kind == TY_UINT)
        return ty_ulong;                /* long cannot hold every unsigned int */
    return a;
}

/* ---- compatibility ---------------------------------------------------- */

static int params_compatible(struct type *a, struct type *b)
{
    struct param *p, *q;

    if (a->oldstyle && b->oldstyle)
        return 1;
    if (a->oldstyle || b->oldstyle) {   /* 6.7.5.3p15, without a K&R definition's types */
        struct type *f = a->oldstyle ? b : a;
        if (f->variadic)
            return 0;
        for (p = f->params; p; p = p->next) {
            struct type *t = unqual(p->type);
            if (t->kind == TY_FLOAT || (is_integer(t) && promote(t) != int_kind(t)))
                return 0;
        }
        return 1;
    }
    if (a->variadic != b->variadic)
        return 0;
    for (p = a->params, q = b->params; p && q; p = p->next, q = q->next)
        if (!compatible_unq(p->type, q->type))
            return 0;
    return !p && !q;
}

int compatible_unq(struct type *a, struct type *b)
{
    a = unqual(a);
    b = unqual(b);
    if (a == b)
        return 1;
    if (a->kind != b->kind) {
        if (a->kind == TY_ENUM)
            return a->base->kind == b->kind;
        if (b->kind == TY_ENUM)
            return b->base->kind == a->kind;
        return 0;
    }
    switch (a->kind) {
    case TY_PTR:
        return compatible(a->base, b->base);
    case TY_ARRAY:
        if (!compatible(a->base, b->base))
            return 0;
        return a->is_vla || b->is_vla || !a->complete || !b->complete || a->len == b->len;
    case TY_FUNC:
        return compatible(a->base, b->base) && params_compatible(a, b);
    case TY_STRUCT: case TY_UNION: case TY_ENUM: case TY_COMPLEX:
        return a->rec == b->rec;
    default:
        return 1;
    }
}

int compatible(struct type *a, struct type *b)
{
    return a->quals == b->quals && compatible_unq(a, b);
}

struct type *composite(struct type *a, struct type *b)
{
    if (a == b)
        return a;
    if (a->kind != b->kind)
        return a;
    switch (a->kind) {
    case TY_PTR: {
        struct type *c = composite(a->base, b->base);
        if (c == a->base)
            return a;
        return qualify(ptr_to(c), a->quals);
    }
    case TY_ARRAY: {
        struct type *e = composite(a->base, b->base);
        if ((a->complete || a->is_vla || !(b->complete || b->is_vla)) && e == a->base)
            return a;
        if (a->complete || a->is_vla) {
            struct type *t = NEW(&perm, struct type);
            *t = *a;
            t->unqual = t;
            t->ptr_cache = NULL;
            t->base = e;
            return t;
        }
        if (e == b->base)
            return b;
        return array_of(e, b->len, b->complete);
    }
    case TY_FUNC: {
        struct param *p, *q, *head = NULL, **tail = &head;
        if (a->oldstyle)
            return b->oldstyle ? a : b;
        if (b->oldstyle)
            return a;
        for (p = a->params, q = b->params; p && q; p = p->next, q = q->next) {
            struct param *n = NEW(&perm, struct param);
            *n = *p;
            n->type = composite(p->type, q->type);
            n->next = NULL;
            *tail = n;
            tail = &n->next;
        }
        return func_type(composite(a->base, b->base), head, a->variadic, 0);
    }
    default:
        return a;
    }
}

struct member *find_member(struct type *t, struct name *n, uint32_t *off)
{
    struct member *m, *r;

    for (m = t->rec->members; m; m = m->next) {
        if (m->name == n) {
            *off = m->off;
            return m;
        }
        if (!m->name && !m->is_bf && is_record(m->type)) {
            r = find_member(m->type, n, off);
            if (r) {
                *off += m->off;
                return r;
            }
        }
    }
    return NULL;
}

/* ---- printing --------------------------------------------------------- */

static void quals_name(struct buf *b, int q)
{
    if (q & Q_CONST)
        buf_puts(b, "const ");
    if (q & Q_VOLATILE)
        buf_puts(b, "volatile ");
    if (q & Q_RESTRICT)
        buf_puts(b, "restrict ");
}

/* Declarator syntax: the part before and after the (absent) name. */
static void name_before(struct buf *b, struct type *t)
{
    switch (t->kind) {
    case TY_PTR:
        name_before(b, t->base);
        if (t->base->kind != TY_PTR)
            buf_putc(b, ' ');
        if (t->base->kind == TY_ARRAY || t->base->kind == TY_FUNC)
            buf_putc(b, '(');
        buf_putc(b, '*');
        quals_name(b, t->quals);
        break;
    case TY_ARRAY: case TY_FUNC:
        name_before(b, t->base);
        break;
    case TY_COMPLEX:
        quals_name(b, t->quals);
        buf_puts(b, "_Complex ");
        name_before(b, t->base);
        break;
    case TY_STRUCT: case TY_UNION: case TY_ENUM:
        quals_name(b, t->quals);
        buf_puts(b, basic[t->kind].name);
        buf_putc(b, ' ');
        buf_puts(b, t->rec && t->rec->tag ? t->rec->tag->text : "<anonymous>");
        break;
    default:
        quals_name(b, t->quals);
        buf_puts(b, basic[t->kind].name);
        break;
    }
}

static void name_after(struct buf *b, struct type *t)
{
    struct param *p;

    switch (t->kind) {
    case TY_PTR:
        if (t->base->kind == TY_ARRAY || t->base->kind == TY_FUNC)
            buf_putc(b, ')');
        name_after(b, t->base);
        break;
    case TY_ARRAY:
        if (t->is_vla)
            buf_puts(b, "[*]");
        else if (t->complete)
            buf_fmt(b, "[%u]", (unsigned)t->len);
        else
            buf_puts(b, "[]");
        name_after(b, t->base);
        break;
    case TY_FUNC:
        buf_putc(b, '(');
        for (p = t->params; p; p = p->next) {
            type_name(b, p->type);
            if (p->next || t->variadic)
                buf_puts(b, ", ");
        }
        if (t->variadic)
            buf_puts(b, "...");
        else if (!t->params && !t->oldstyle)
            buf_puts(b, "void");
        buf_putc(b, ')');
        name_after(b, t->base);
        break;
    default:
        break;
    }
}

void type_name(struct buf *b, struct type *t)
{
    name_before(b, t);
    name_after(b, t);
}

const char *type_str(struct type *t)
{
    static struct buf ring[4];
    static int n;
    struct buf *b = &ring[n];

    n = (n + 1) & 3;
    b->len = 0;
    type_name(b, t);
    buf_putc(b, 0);
    return (const char *)b->p;
}
