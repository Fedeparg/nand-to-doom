/* Declarations: scopes, specifiers, declarators, records, enums, functions. */
#include <stdlib.h>
#include <string.h>
#include "ncc1.h"

struct symbol *statics;                 /* every entity with static storage or a body */
static struct symbol **statics_tail = &statics;
struct symbol *cur_func;
int scope_depth;
int func_has_vla;

static struct symbol *scope_syms;       /* symbols of the current scope */
static struct {
    struct symbol **saved;
    int cap;
} scopes;
static int proto_depth;                 /* inside a parameter list */
static struct label *labels;

enum storage { SC_NONE, SC_TYPEDEF, SC_EXTERN, SC_STATIC, SC_AUTO, SC_REGISTER };

struct attrs {
    uint32_t align;
    int packed, weak, noreturn, noinline;
    int mode;                           /* 1 QI, 2 HI, 4 SI, 8 DI, 14 SF, 18 DF */
    const char *alias;
    const char *asmname;
};
static struct attrs attrs;

struct spec {
    struct type *type;
    int storage, is_inline;
    struct attrs attrs;
};

struct declr {
    struct name *name;
    loc_t loc;
    struct type *type;
    struct dmod *mods;                  /* closest to the identifier first */
};

enum { D_PTR, D_ARRAY, D_FUNC };
struct dmod {
    struct dmod *next;
    int kind, quals;
    int complete, is_vla, star;
    uint32_t len;
    struct node *vla_len;
    struct param *params;
    int variadic, oldstyle;
    loc_t loc;
};

static void declarator(struct declr *d, struct type *base, int abstract);
static void declspecs(struct spec *sp, int storage_ok);

/* ---- token helpers ---------------------------------------------------- */

void expect(int kind, const char *what)
{
    if (tok.kind != kind)
        fatal_at(tok.loc, "expected %s before '%s'", what, tok_text(&tok));
    next();
}

int accept_tok(int kind)
{
    if (tok.kind != kind)
        return 0;
    next();
    return 1;
}

/* ---- scopes ----------------------------------------------------------- */

void enter_scope(void)
{
    if (scope_depth == scopes.cap) {
        scopes.cap = scopes.cap ? scopes.cap * 2 : 16;
        scopes.saved = xrealloc(scopes.saved, (size_t)scopes.cap * sizeof *scopes.saved);
    }
    scopes.saved[scope_depth++] = scope_syms;
    scope_syms = NULL;
}

void leave_scope(void)
{
    struct symbol *s;

    for (s = scope_syms; s; s = s->scope_next) {
        if (s->kind == SYM_TAG)
            s->name->tag = s->shadow;
        else
            s->name->sym = s->shadow;
    }
    scope_syms = scopes.saved[--scope_depth];
}

struct symbol *new_symbol(struct name *n, int kind, struct type *t, loc_t loc)
{
    struct symbol *s = NEW(&perm, struct symbol);

    s->name = n;
    s->kind = (uint8_t)kind;
    s->type = t;
    s->loc = loc;
    s->scope = scope_depth;
    s->slot = -1;
    return s;
}

void bind_sym(struct symbol *s)
{
    if (!s->name)
        return;
    s->scope = scope_depth;
    s->scope_next = scope_syms;
    scope_syms = s;
    if (s->kind == SYM_TAG) {
        s->shadow = s->name->tag;
        s->name->tag = s;
    } else {
        s->shadow = s->name->sym;
        s->name->sym = s;
    }
}

static void add_static(struct symbol *s)
{
    *statics_tail = s;
    statics_tail = &s->all_next;
}

struct symbol *anon_static(struct type *t, const char *prefix)
{
    static int counter;
    struct symbol *s = new_symbol(NULL, SYM_VAR, t, tok.loc);
    struct buf b;

    b.p = NULL;
    b.len = b.cap = 0;
    buf_fmt(&b, "%s.%d", prefix, counter++);
    s->asmname = intern((const char *)b.p, b.len)->text;
    free(b.p);
    s->linkage = LK_INTERN;
    s->is_static_dur = 1;
    s->defined = 1;
    add_static(s);
    return s;
}

struct symbol *new_local(struct name *n, struct type *t, loc_t loc)
{
    struct symbol *s = new_symbol(n, SYM_VAR, t, loc);

    s->defined = 1;
    return s;
}

struct symbol *implicit_function(struct name *n, loc_t loc)
{
    struct symbol *s = n->ext;

    if (!s) {
        s = new_symbol(n, SYM_FUNC, func_type(ty_int, NULL, 0, 1), loc);
        s->scope = 0;
        s->linkage = LK_EXTERN;
        s->asmname = n->text;
        s->implicit = 1;
        n->ext = s;
        add_static(s);
    }
    return s;
}

/* A library function called by generated code, whatever the program declared. */
struct symbol *runtime_symbol(const char *name)
{
    struct name *n = intern_s(name);
    struct symbol *s = n->ext;

    if (!s || s->linkage != LK_EXTERN) {
        s = NEW(&perm, struct symbol);
        s->name = n;
        s->kind = SYM_FUNC;
        s->type = func_type(ty_void, NULL, 0, 1);
        s->linkage = LK_EXTERN;
        s->asmname = n->text;
        if (!n->ext) {
            n->ext = s;
            s->implicit = 1;
            add_static(s);
        }
    }
    return s;
}

/* ---- attributes ------------------------------------------------------- */

static void skip_parens(void)           /* at '(' */
{
    int depth = 0;

    do {
        if (tok.kind == '(')
            depth++;
        else if (tok.kind == ')')
            depth--;
        else if (tok.kind == T_EOF)
            fatal_at(tok.loc, "unbalanced parentheses");
        next();
    } while (depth > 0);
}

static int attr_is(struct name *n, const char *s)
{
    const char *t = n->text;
    size_t l = strlen(s);

    if (strcmp(t, s) == 0)
        return 1;
    return t[0] == '_' && t[1] == '_' && strncmp(t + 2, s, l) == 0 && strcmp(t + 2 + l, "__") == 0;
}

static void one_attribute(void)
{
    struct name *n = tok.name;
    loc_t loc = tok.loc;

    if (!n)
        fatal_at(loc, "expected an attribute name");
    next();
    if (attr_is(n, "packed")) {
        attrs.packed = 1;
    } else if (attr_is(n, "noreturn")) {
        attrs.noreturn = 1;
    } else if (attr_is(n, "weak")) {
        attrs.weak = 1;
    } else if (attr_is(n, "noinline")) {
        attrs.noinline = 1;
    } else if (attr_is(n, "aligned")) {
        attrs.align = 16;
        if (accept_tok('(')) {
            uint64_t v = const_int("alignment", NULL);
            if (v == 0 || (v & (v - 1)) || v > 65536)
                error_at(loc, "alignment is not a power of two");
            else
                attrs.align = (uint32_t)v;
            expect(')', "')'");
        }
    } else if (attr_is(n, "alias") && tok.kind == '(') {
        next();
        if (tok.kind == T_STRING)
            attrs.alias = intern((const char *)tok.str, tok.len)->text;
        next();
        expect(')', "')'");
    } else if (attr_is(n, "mode") && tok.kind == '(') {
        next();
        if (tok.name) {
            struct name *m = tok.name;
            attrs.mode = attr_is(m, "QI") || attr_is(m, "byte") ? 1 : attr_is(m, "HI") ? 2
                : attr_is(m, "SI") || attr_is(m, "word") || attr_is(m, "pointer") ? 4
                : attr_is(m, "DI") ? 8 : attr_is(m, "SF") ? 14 : attr_is(m, "DF") ? 18 : 0;
        }
        if (!attrs.mode)
            error_at(loc, "unsupported machine mode");
        next();
        expect(')', "')'");
    } else if (attr_is(n, "scalar_storage_order")) {
        error_at(loc, "reverse storage order is not supported");
        skip_parens();
    } else if (attr_is(n, "vector_size")) {
        fatal_at(loc, "vector types are not supported");
    } else if (tok.kind == '(') {
        skip_parens();
    }
}

void skip_attributes(void)
{
    for (;;) {
        if (accept_tok(K_ATTRIBUTE)) {
            expect('(', "'('");
            expect('(', "'('");
            while (tok.kind != ')') {
                if (accept_tok(','))
                    continue;
                one_attribute();
            }
            next();
            expect(')', "')'");
        } else if (tok.kind == K_ASM && peek()->kind == '(') {
            next();
            next();
            if (tok.kind != T_STRING)
                fatal_at(tok.loc, "expected a string in the assembly name");
            attrs.asmname = intern((const char *)tok.str, tok.len)->text;
            next();
            expect(')', "')'");
        } else {
            break;
        }
    }
}

static void take_attrs(struct attrs *a)         /* merge the pending ones into *a */
{
    if (attrs.align > a->align)
        a->align = attrs.align;
    a->packed |= attrs.packed;
    a->weak |= attrs.weak;
    a->noinline |= attrs.noinline;
    a->noreturn |= attrs.noreturn;
    if (attrs.mode)
        a->mode = attrs.mode;
    if (attrs.alias)
        a->alias = attrs.alias;
    if (attrs.asmname)
        a->asmname = attrs.asmname;
    memset(&attrs, 0, sizeof attrs);
}

static struct type *apply_mode(struct type *t, int mode, loc_t loc)
{
    int u;

    if (!mode)
        return t;
    if (mode == 14)
        return ty_float;
    if (mode == 18)
        return ty_double;
    if (!is_integer(t)) {
        error_at(loc, "mode attribute on a non-integer type");
        return t;
    }
    u = is_unsigned(t);
    switch (mode) {
    case 1: return u ? ty_uchar : ty_schar;
    case 2: return u ? ty_ushort : ty_short;
    case 4: return u ? ty_uint : ty_int;
    default: return u ? ty_ullong : ty_llong;
    }
}

/* ---- records and enums ------------------------------------------------ */

static void check_duplicate(struct type *t, struct member *upto, struct member *m)
{
    struct member *q;
    uint32_t off;

    if (m->name) {
        for (q = t->rec->members; q && q != upto; q = q->next)
            if (q->name == m->name
                || (!q->name && !q->is_bf && is_record(q->type) && find_member(q->type, m->name, &off))) {
                error_at(tok.loc, "duplicate member '%s'", m->name->text);
                return;
            }
    }
}

static uint64_t round_up64(uint64_t v, uint32_t a)
{
    return (v + a - 1) & ~(uint64_t)(a - 1);
}

/* Positions are kept in bits. */
static void layout_member(struct type *t, struct member *m, uint64_t *bits, int packed,
                          uint32_t pack, uint32_t align_attr, loc_t loc)
{
    struct record *r = t->rec;
    uint32_t align = type_align(m->type), size = type_size(m->type);
    uint64_t pos;

    if (packed && !(pack && m->is_bf))  /* GCC: under #pragma pack a packed bit-field still gives */
        align = 1;                      /* the record the alignment of its type, up to the pragma's */
    if (pack && align > pack)
        align = pack;
    if (pack && align_attr > pack)
        align_attr = pack;              /* it even limits the aligned attribute, as in GCC */
    if (pack && m->is_bf)
        packed = 1;                     /* #pragma pack(N): bit-fields leave no gaps */
    if (align_attr > align)
        align = align_attr;
    if (m->is_bf) {
        uint32_t w = m->bitwidth, unit = size * 8;
        pos = t->kind == TY_UNION ? 0 : *bits;
        if (w == 0) {
            pos = round_up64(pos, unit);
            if (t->kind != TY_UNION)
                *bits = pos;
            return;
        }
        if (align_attr)
            pos = round_up64(pos, align_attr * 8);
        if (!packed && pos / unit != (pos + w - 1) / unit)      /* also when the attribute moved it */
            pos = round_up64(pos, unit);
        if (packed) {
            uint32_t first = (uint32_t)(pos / 8), n = (uint32_t)((pos + w - 1) / 8) - first + 1, u = 1;
            while (u < n)
                u *= 2;
            if (u > 8) {
                error_at(loc, "packed bit-field spans more than 8 bytes");
                u = 8;
            }
            m->off = first;
            m->unit = (uint8_t)u;
            m->packed = 1;
        } else {
            uint32_t u = 1;
            while (pos / (8 * u) != (pos + w - 1) / (8 * u))
                u *= 2;
            m->off = (uint32_t)(pos / (8 * u)) * u;
            m->unit = (uint8_t)u;
        }
        m->bitoff = (uint8_t)(pos - (uint64_t)m->off * 8);
        pos += w;
        if (m->name && align > r->align)        /* one without a name only takes space */
            r->align = align;
    } else {
        pos = t->kind == TY_UNION ? 0 : round_up64(*bits, 8);
        pos = round_up64(pos, align * 8);
        m->off = (uint32_t)(pos / 8);
        m->packed = (uint8_t)(align < type_align(m->type));
        if (pos / 8 + size > 0x7fffffffu) {
            error_at(loc, "record is too large");
            size = 0;
        }
        pos += (uint64_t)size * 8;
        if (align > r->align)
            r->align = align;
    }
    if (t->kind != TY_UNION || pos > *bits)
        *bits = pos;
}

static void record_body(struct type *t, struct attrs *ra)
{
    uint32_t pack;
    struct record *r = t->rec;
    struct member **tail = &r->members, *m;
    uint64_t bits = 0;
    /* The packed attribute may follow the body: remember what layout needs. */
    struct item { struct item *next; struct member *m; uint32_t align; int packed; loc_t loc; }
        *items = NULL, **itail = &items, *it;

    r->being_defined = 1;
    r->align = 1;
    while (tok.kind != '}') {
        struct spec sp;
        if (tok.kind == T_EOF)
            fatal_at(tok.loc, "unexpected end of file in a struct or union");
        if (accept_tok(';'))
            continue;
        if (tok.kind == K_STATIC_ASSERT) {
            static_assert_decl();
            continue;
        }
        if (!starts_type(&tok) && tok.kind != K_EXTENSION && tok.kind != K_ATTRIBUTE)
            fatal_at(tok.loc, "expected a member declaration before '%s'", tok_text(&tok));
        declspecs(&sp, 0);
        for (;;) {
            struct declr d;
            struct attrs a = sp.attrs;
            loc_t loc = tok.loc;
            m = NEW(&perm, struct member);
            if (tok.kind == ';') {      /* anonymous record, or nothing useful */
                if (is_record(sp.type)) {
                    if (sp.type->rec->tag)
                        break;
                    m->type = sp.type;
                } else {
                    break;
                }
            } else {
                if (tok.kind == ':') {
                    d.name = NULL;
                    d.type = sp.type;
                } else {
                    declarator(&d, sp.type, 0);
                }
                m->name = d.name;
                m->type = d.type;
                if (tok.kind == ':') {
                    uint64_t w;
                    next();
                    w = const_int("bit-field width", NULL);
                    if (!is_integer(m->type)) {
                        error_at(loc, "bit-field has a non-integer type");
                        m->type = ty_int;
                    }
                    if (w > (m->type->kind == TY_BOOL ? 1 : type_size(m->type) * 8)) {
                        error_at(loc, "bit-field is wider than its type");
                        w = 1;
                    }
                    if (w == 0 && m->name)
                        error_at(loc, "zero width for bit-field '%s'", m->name->text);
                    m->is_bf = 1;
                    m->bitwidth = (uint8_t)w;
                }
                skip_attributes();
                take_attrs(&a);
                m->type = apply_mode(m->type, a.mode, loc);
            }
            if (m->type->kind == TY_FUNC) {
                error_at(loc, "member has a function type");
                m->type = ty_int;
            }
            if (is_vm(m->type)) {
                error_at(loc, "member has a variably modified type");
                m->type = ty_int;
            }
            if (r->flex)
                error_at(loc, "flexible array member is not the last one");
            if (m->type->kind == TY_ARRAY && !m->type->complete && is_complete(m->type->base)) {
                if (t->kind == TY_STRUCT)
                    r->flex = 1;
            } else if (!is_complete(m->type)) {
                error_at(loc, "member '%s' has an incomplete type",
                         m->name ? m->name->text : "<unnamed>");
                m->type = ty_int;
            }
            check_duplicate(t, NULL, m);
            it = NEW(&fnmem, struct item);
            it->m = m;
            it->align = a.align;
            it->packed = a.packed;
            it->loc = loc;
            *itail = it;
            itail = &it->next;
            /* unnamed bit-fields only take space */
            if (!(m->is_bf && !m->name)) {
                *tail = m;
                tail = &m->next;
            }
            if (!accept_tok(','))
                break;
        }
        if (tok.kind != '}')
            expect(';', "';'");
    }
    pack = (uint32_t)pack_align;        /* the one in force at the closing brace */
    next();
    skip_attributes();
    take_attrs(ra);
    for (it = items; it; it = it->next)
        layout_member(t, it->m, &bits, ra->packed || it->packed, pack, it->align, it->loc);
    if (ra->align > r->align)
        r->align = ra->align;
    r->size = (uint32_t)round_up64(round_up64(bits, 8) / 8, r->align);
    for (m = r->members; m; m = m->next)        /* stay inside the object */
        if (m->is_bf && m->off + m->unit > r->size) {
            uint32_t d = m->off + m->unit - r->size;
            if (m->packed && r->size >= m->unit && (uint32_t)m->bitoff + 8 * d + m->bitwidth <= 64u && m->off >= d
                && m->bitoff + 8 * d + m->bitwidth <= m->unit * 8u) {
                m->off -= d;
                m->bitoff = (uint8_t)(m->bitoff + 8 * d);
            } else {                            /* what is left of the record: 3, 5, 6 or 7 bytes */
                m->unit = (uint8_t)(r->size - m->off);
            }
        }
    r->complete = 1;
    r->being_defined = 0;
}

static struct type *record_spec(int kind)       /* after struct/union */
{
    struct symbol *s = NULL;
    struct name *tag = NULL;
    struct type *t;
    struct attrs ra;
    loc_t loc;

    memset(&ra, 0, sizeof ra);
    skip_attributes();
    take_attrs(&ra);
    loc = tok.loc;
    if (tok.kind == T_IDENT) {
        tag = tok.name;
        next();
        s = tag->tag;
        /* "struct s {" and "struct s;" declare in this scope */
        if (s && s->scope != scope_depth && (tok.kind == '{' || tok.kind == ';'))
            s = NULL;
        if (s && s->type->kind != kind) {
            error_at(loc, "'%s' is a different kind of tag", tag->text);
            s = NULL;
        }
    } else if (tok.kind != '{') {
        fatal_at(tok.loc, "expected a tag or '{' before '%s'", tok_text(&tok));
    }
    if (s) {
        t = s->type;
    } else {
        static int ids;
        t = new_type(kind);
        t->align = 1;
        t->rec = NEW(&perm, struct record);
        t->rec->tag = tag;
        t->rec->loc = loc;
        t->rec->align = 1;
        t->rec->id = ids++;
        if (tag) {
            if (proto_depth && tok.kind != '{')
                warn_at(loc, "'%s' declared inside a parameter list", tag->text);
            s = new_symbol(tag, SYM_TAG, t, loc);
            bind_sym(s);
        }
    }
    if (tok.kind == '{') {
        if (t->rec->complete || t->rec->being_defined)
            fatal_at(loc, "redefinition of '%s'", tag ? tag->text : "record");
        next();
        nest_in(loc);
        record_body(t, &ra);
        nest_out();
    }
    return t;
}

static struct type *enum_spec(void)
{
    struct symbol *s = NULL;
    struct name *tag = NULL;
    struct type *t;
    struct attrs ra;
    loc_t loc;

    memset(&ra, 0, sizeof ra);
    skip_attributes();
    loc = tok.loc;
    if (tok.kind == T_IDENT) {
        tag = tok.name;
        next();
        s = tag->tag;
        if (s && s->scope != scope_depth && (tok.kind == '{' || tok.kind == ';'))
            s = NULL;
        if (s && s->type->kind != TY_ENUM) {
            error_at(loc, "'%s' is a different kind of tag", tag->text);
            s = NULL;
        }
    } else if (tok.kind != '{') {
        fatal_at(tok.loc, "expected a tag or '{' before '%s'", tok_text(&tok));
    }
    if (s) {
        t = s->type;
    } else {
        t = new_type(TY_ENUM);
        t->base = ty_uint;
        t->rec = NEW(&perm, struct record);
        t->rec->tag = tag;
        t->rec->loc = loc;
        if (tag)
            bind_sym(new_symbol(tag, SYM_TAG, t, loc));
        if (tok.kind != '{')
            warn_at(loc, "enum '%s' used before its definition", tag->text);
    }
    if (tok.kind == '{') {
        uint64_t v = 0;
        int neg = 0, big = 0;
        struct type *vt = ty_int;
        struct econ { struct econ *next; struct symbol *sym; } *all = NULL, *ec;
        if (t->rec->complete)
            error_at(loc, "redefinition of enum '%s'", tag ? tag->text : "");
        next();
        do {
            struct name *n = tok.name;
            struct symbol *c;
            loc_t cl = tok.loc;
            if (tok.kind == '}')
                break;
            expect(T_IDENT, "an identifier");
            skip_attributes();
            if (accept_tok('=')) {
                v = const_int("enumerator value", &vt);
                if (is_unsigned(vt) ? v > 0xffffffffu
                                    : v + 0x80000000u > (uint64_t)0x17fffffffu)
                    error_at(cl, "enumerator '%s' does not fit in 32 bits", n->text);
            }
            if (n->sym && n->sym->scope == scope_depth)
                error_at(cl, "redefinition of '%s'", n->text);
            c = new_symbol(n, SYM_ENUMCON, ty_int, cl);
            if (!(v >> 63) && v > 0x7fffffffu) {
                c->type = ty_uint;
                big = 1;
            } else if (v >> 63)
                neg = 1;
            c->val = v;
            bind_sym(c);
            ec = NEW(&fnmem, struct econ);
            ec->sym = c;
            ec->next = all;
            all = ec;
            v++;
        } while (accept_tok(','));
        expect('}', "'}'");
        t->base = neg ? ty_int : ty_uint;
        t->rec->complete = 1;
        if (big && neg)
            error_at(loc, "no 32-bit type holds all the values of the enum");
        for (ec = big ? all : NULL; ec; ec = ec->next)
            ec->sym->type = ty_uint;    /* like GCC, once the enum is complete */
    }
    skip_attributes();
    take_attrs(&ra);
    return t;
}

/* ---- specifiers ------------------------------------------------------- */

int starts_type(struct token *t)
{
    switch (t->kind) {
    case K_CHAR: case K_CONST: case K_DOUBLE: case K_ENUM: case K_FLOAT: case K_INT: case K_LONG:
    case K_RESTRICT: case K_SHORT: case K_SIGNED: case K_STRUCT: case K_UNION: case K_UNSIGNED:
    case K_VOID: case K_VOLATILE: case K_BOOL: case K_COMPLEX: case K_VA_LIST: case K_TYPEOF:
    case K_ATTRIBUTE: case K_ALIGNAS:
        return 1;
    case T_IDENT:
        return t->name->sym && t->name->sym->kind == SYM_TYPEDEF;
    default:
        return 0;
    }
}

int starts_decl(void)
{
    if (tok.kind == T_IDENT && peek()->kind == ':')
        return 0;                       /* a label may reuse a typedef name */
    if (starts_type(&tok))
        return 1;
    switch (tok.kind) {
    case K_AUTO: case K_EXTERN: case K_INLINE: case K_REGISTER: case K_STATIC: case K_TYPEDEF:
    case K_STATIC_ASSERT: case K_NORETURN: case K_ATTRIBUTE:
        return 1;
    default:
        return 0;
    }
}

static struct type *typeof_spec(void)
{
    struct type *t;

    expect('(', "'('");
    if (starts_type(&tok)) {
        t = type_name_parse();
    } else {
        t = expr()->type;
    }
    expect(')', "')'");
    return t;
}

static void declspecs(struct spec *sp, int storage_ok)
{
    struct type *t = NULL;
    int quals = 0, sign = 0, longs = 0, shorts = 0, base = 0, cplx = 0;
    loc_t loc = tok.loc;

    memset(sp, 0, sizeof *sp);
    for (;;) {
        int k = tok.kind, sc = SC_NONE;
        switch (k) {
        case K_EXTENSION:
            next();
            continue;
        case K_ATTRIBUTE:
            skip_attributes();
            take_attrs(&sp->attrs);
            continue;
        case K_CONST: quals |= Q_CONST; next(); continue;
        case K_VOLATILE: quals |= Q_VOLATILE; next(); continue;
        case K_RESTRICT: quals |= Q_RESTRICT; next(); continue;
        case K_INLINE: sp->is_inline = 1; next(); continue;
        case K_NORETURN: sp->attrs.noreturn = 1; next(); continue;
        case K_ALIGNAS: {
            loc_t loc = tok.loc;
            uint64_t v;
            next();
            expect('(', "'('");
            v = starts_type(&tok) ? type_align(type_name_parse()) : const_int("alignment", NULL);
            expect(')', "')'");
            if ((v & (v - 1)) || v > 65536)
                error_at(loc, "alignment is not a power of two");
            else if (v > sp->attrs.align)
                sp->attrs.align = (uint32_t)v;
            continue;
        }
        case K_TYPEDEF: sc = SC_TYPEDEF; break;
        case K_EXTERN: sc = SC_EXTERN; break;
        case K_STATIC: sc = SC_STATIC; break;
        case K_AUTO: sc = SC_AUTO; break;
        case K_REGISTER: sc = SC_REGISTER; break;
        case K_SIGNED: case K_UNSIGNED:
            if (sign || t)
                goto bad;
            sign = k;
            next();
            continue;
        case K_LONG:
            if (longs == 2 || shorts || t)
                goto bad;
            longs++;
            next();
            continue;
        case K_SHORT:
            if (longs || shorts || t)
                goto bad;
            shorts = 1;
            next();
            continue;
        case K_COMPLEX:
            cplx = 1;
            next();
            continue;
        case K_INT: case K_CHAR: case K_FLOAT: case K_DOUBLE: case K_VOID: case K_BOOL:
            if (base || t)
                goto bad;
            base = k;
            next();
            continue;
        case K_STRUCT: case K_UNION: case K_ENUM: case K_VA_LIST: case K_TYPEOF:
            if (base || t || sign || longs || shorts)
                goto bad;
            next();
            if (k == K_VA_LIST)
                t = ty_voidp;
            else if (k == K_TYPEOF)
                t = typeof_spec();
            else if (k == K_ENUM)
                t = enum_spec();
            else
                t = record_spec(k == K_STRUCT ? TY_STRUCT : TY_UNION);
            continue;
        case T_IDENT:
            if (!base && !t && !sign && !longs && !shorts && !cplx && tok.name->sym
                && tok.name->sym->kind == SYM_TYPEDEF) {
                t = tok.name->sym->type;
                next();
                continue;
            }
            goto done;
        default:
            goto done;
        }
        if (!storage_ok)
            error_at(tok.loc, "storage class '%s' is not allowed here", tok_text(&tok));
        else if (sp->storage)
            error_at(tok.loc, "multiple storage classes");
        sp->storage = sc;
        next();
    }
bad:
    fatal_at(tok.loc, "invalid combination of type specifiers at '%s'", tok_text(&tok));
done:
    if (cplx && (t || base == K_VOID || base == K_BOOL))
        goto bad;
    if (cplx && !base && !sign && !longs && !shorts)
        base = K_DOUBLE;
    if (!t) {
        int u = sign == K_UNSIGNED;
        if (!base && !sign && !longs && !shorts)
            warn_at(loc, "type defaults to int");
        if ((base == K_VOID || base == K_BOOL || base == K_FLOAT) && (sign || longs || shorts))
            goto bad;
        if (base == K_CHAR && (longs || shorts))
            goto bad;
        if (base == K_DOUBLE && (sign || shorts || longs > 1))
            goto bad;
        switch (base) {
        case K_VOID: t = ty_void; break;
        case K_BOOL: t = ty_bool; break;
        case K_CHAR: t = sign == K_SIGNED ? ty_schar : u ? ty_uchar : ty_char; break;
        case K_FLOAT: t = ty_float; break;
        case K_DOUBLE: t = longs ? ty_ldouble : ty_double; break;
        default:
            if (shorts)
                t = u ? ty_ushort : ty_short;
            else if (longs == 2)
                t = u ? ty_ullong : ty_llong;
            else if (longs)
                t = u ? ty_ulong : ty_long;
            else
                t = u ? ty_uint : ty_int;
            break;
        }
        if (cplx)
            t = complex_of(t);
    }
    sp->type = qualify(t, quals);
}

/* ---- declarators ------------------------------------------------------ */

static void add_mod(struct dmod ***tail, struct dmod *m)
{
    **tail = m;
    *tail = &m->next;
}

static struct type *adjust_param(struct type *t, int quals)
{
    if (t->kind == TY_ARRAY)
        return qualify(ptr_to(t->base), quals);
    if (t->kind == TY_FUNC)
        return ptr_to(t);
    return t;
}

static int array_quals;                 /* qualifiers inside the last [] parsed */

static void param_list(struct dmod *m)          /* after '(' */
{
    struct param **tail = &m->params;

    if (tok.kind == ')') {
        next();
        m->oldstyle = 1;
        return;
    }
    proto_depth++;
    enter_scope();
    if (tok.kind == T_IDENT && !starts_type(&tok)) {    /* K&R identifier list */
        m->oldstyle = 1;
        do {
            struct param *p = NEW(&perm, struct param);
            p->name = tok.name;
            p->loc = tok.loc;
            expect(T_IDENT, "a parameter name");
            *tail = p;
            tail = &p->next;
        } while (accept_tok(','));
    } else {
        for (;;) {
            struct spec sp;
            struct declr d;
            struct param *p;
            if (accept_tok(T_ELLIPSIS)) {
                if (!m->params)
                    error_at(m->loc, "a named parameter is needed before '...'");
                m->variadic = 1;
                break;
            }
            if (!starts_decl() && tok.kind != K_EXTENSION)
                fatal_at(tok.loc, "expected a parameter declaration before '%s'", tok_text(&tok));
            declspecs(&sp, 1);
            array_quals = 0;
            nest_in(tok.loc);
            declarator(&d, sp.type, 1);
            nest_out();
            skip_attributes();
            take_attrs(&sp.attrs);
            if (d.type->kind == TY_VOID && !d.name && !m->params && tok.kind == ')')
                break;
            p = NEW(&perm, struct param);
            p->loc = d.loc;
            p->name = d.name;
            p->type = apply_mode(adjust_param(d.type, array_quals), sp.attrs.mode, d.loc);
            if (p->type->kind == TY_VOID)
                error_at(d.loc, "parameter has type void");
            p->sym = new_local(d.name, p->type, d.loc);
            p->sym->is_param = 1;
            if (d.type->kind == TY_ARRAY && d.type->is_vla)
                p->size_expr = d.type->vla_len;
            if (d.name) {
                if (d.name->sym && d.name->sym->scope == scope_depth)
                    error_at(d.loc, "duplicate parameter '%s'", d.name->text);
                bind_sym(p->sym);
            }
            *tail = p;
            tail = &p->next;
            if (!accept_tok(','))
                break;
        }
    }
    leave_scope();
    proto_depth--;
    expect(')', "')'");
}

static void array_suffix(struct dmod *m)        /* after '[' */
{
    int quals = 0;

    for (;;) {
        if (tok.kind == K_CONST)
            quals |= Q_CONST;
        else if (tok.kind == K_VOLATILE)
            quals |= Q_VOLATILE;
        else if (tok.kind == K_RESTRICT)
            quals |= Q_RESTRICT;
        else if (tok.kind != K_STATIC)
            break;
        next();
    }
    m->quals = quals;
    if (tok.kind == ']') {
        next();
        return;
    }
    if (tok.kind == '*' && peek()->kind == ']') {
        next();
        next();
        m->is_vla = m->star = 1;
        return;
    }
    {
        loc_t loc = tok.loc;
        struct node *e = rvalue(assign_expr());
        if (!is_integer(e->type)) {
            if (e->op != N_ERROR)
                error_at(loc, "array size is not an integer");
            m->complete = 1;
            m->len = 1;
        } else if (e->op == N_NUM) {
            m->complete = 1;
            m->len = (uint32_t)e->val;
            if (!is_unsigned(e->type) && e->val >> 63) {
                error_at(loc, "array size is negative");
                m->len = 1;
            } else if (e->val > 0x7fffffffu) {
                error_at(loc, "array is too large");
                m->len = 1;
            }
        } else {
            m->is_vla = 1;
            m->vla_len = mk_cast(e, ty_uint);
        }
    }
    expect(']', "']'");
}

/* Collects modifiers in application order from the identifier outwards. */
static void declarator_mods(struct declr *d, struct dmod ***tail, int abstract)
{
    struct dmod *ptrs = NULL, *m;

    skip_attributes();
    while (tok.kind == '*') {
        m = NEW(&fnmem, struct dmod);
        m->kind = D_PTR;
        m->loc = tok.loc;
        next();
        for (;;) {
            if (accept_tok(K_CONST))
                m->quals |= Q_CONST;
            else if (accept_tok(K_VOLATILE))
                m->quals |= Q_VOLATILE;
            else if (accept_tok(K_RESTRICT))
                m->quals |= Q_RESTRICT;
            else if (tok.kind == K_ATTRIBUTE)
                skip_attributes();
            else
                break;
        }
        m->next = ptrs;
        ptrs = m;
    }
    if (tok.kind == '(') {
        /* nested declarator, or the parameter list of an abstract function */
        struct token *p = peek();
        if (!abstract || !(p->kind == ')' || p->kind == K_REGISTER
                            || (starts_type(p) && p->kind != K_ATTRIBUTE))) {
            next();
            nest_in(tok.loc);
            declarator_mods(d, tail, abstract);
            nest_out();
            expect(')', "')'");
        }
    } else if (tok.kind == T_IDENT) {
        d->name = tok.name;
        d->loc = tok.loc;
        next();
    } else if (!abstract) {
        fatal_at(tok.loc, "expected an identifier or '(' before '%s'", tok_text(&tok));
    }
    for (;;) {
        loc_t loc = tok.loc;
        if (tok.kind != '[' && tok.kind != '(')
            break;
        m = NEW(&fnmem, struct dmod);
        m->loc = loc;
        if (tok.kind == '[') {
            next();
            m->kind = D_ARRAY;
            array_suffix(m);
        } else {
            next();
            m->kind = D_FUNC;
            param_list(m);
        }
        add_mod(tail, m);
    }
    while (ptrs) {
        m = ptrs;
        ptrs = m->next;
        m->next = NULL;
        add_mod(tail, m);
    }
}

static struct type *apply_mods(struct dmod *m, struct type *t)
{
    if (!m)
        return t;
    t = apply_mods(m->next, t);         /* farthest first */
    switch (m->kind) {
    case D_PTR:
        return qualify(ptr_to(t), m->quals);
    case D_ARRAY:
        array_quals = m->quals;
        if (t->kind == TY_FUNC || !is_complete(t)) {
            error_at(m->loc, "array of elements with type '%s'", type_str(t));
            t = ty_int;
        }
        if (m->complete && type_size(t) && m->len > 0x7fffffffu / type_size(t)) {
            error_at(m->loc, "array is too large");
            m->len = 1;
        }
        t = array_of(t, m->len, m->complete);
        if (m->is_vla) {
            t->is_vla = 1;
            t->vla_len = m->vla_len;
            if (!proto_depth && scope_depth == 0)
                error_at(m->loc, "variable-length array at file scope");
        }
        return t;
    default:
        if (t->kind == TY_FUNC || t->kind == TY_ARRAY) {
            error_at(m->loc, "function returning type '%s'", type_str(t));
            t = ty_int;
        }
        return func_type(t, m->params, m->variadic, m->oldstyle);
    }
}

static void declarator(struct declr *d, struct type *base, int abstract)
{
    struct dmod *mods = NULL, **tail = &mods;

    d->name = NULL;
    d->loc = tok.loc;
    declarator_mods(d, &tail, abstract);
    array_quals = 0;
    d->type = apply_mods(mods, base);
    if (mods && mods->kind != D_ARRAY)
        array_quals = 0;
    d->mods = mods;
}

struct type *type_name_parse(void)
{
    struct spec sp;
    struct declr d;

    if (!starts_type(&tok) && tok.kind != K_EXTENSION && tok.kind != K_ATTRIBUTE)
        fatal_at(tok.loc, "expected a type name before '%s'", tok_text(&tok));
    declspecs(&sp, 0);
    declarator(&d, sp.type, 1);
    if (d.name)
        error_at(d.loc, "unexpected name '%s' in a type name", d.name->text);
    return d.type;
}

/* ---- variably modified types ------------------------------------------ */

void add_stmt(struct stmt *s)
{
    *cur_tail = s;
    cur_tail = &s->next;
}

/* Emit code computing the size of every array type inside t that needs it. */
void eval_vla_sizes(struct type *t, loc_t loc)
{
    struct stmt *s;
    struct node *len;

    if (!is_vm(t))
        return;
    eval_vla_sizes(t->base, loc);
    if (t->kind != TY_ARRAY || !t->is_vla || t->vla_size)
        return;
    if (!t->vla_len) {
        error_at(loc, "[*] is only allowed in a prototype");
        t->vla_len = mk_num(ty_uint, 1, loc);
    }
    if (scope_depth == 0)
        return;
    t->vla_size = new_local(NULL, ty_uint, loc);
    len = mk_binary(N_MUL, t->vla_len, mk_cast(mk_sizeof(t->base, loc), ty_uint), loc);
    s = new_stmt(S_VLA, loc);
    s->sym = t->vla_size;
    s->e = len;
    add_stmt(s);
}

/* ---- declarations ----------------------------------------------------- */

void static_assert_decl(void)
{
    loc_t loc = tok.loc;
    uint64_t v;

    next();
    expect('(', "'('");
    v = const_int("static assertion", NULL);
    if (accept_tok(',')) {
        if (tok.kind != T_STRING)
            fatal_at(tok.loc, "expected a string literal");
        if (!v)
            error_at(loc, "static assertion failed: \"%s\"", (const char *)tok.str);
        next();
    } else if (!v) {
        error_at(loc, "static assertion failed");
    }
    expect(')', "')'");
    expect(';', "';'");
}

static void apply_symbol_attrs(struct symbol *s, struct attrs *a)
{
    if (a->align > s->align)
        s->align = a->align;
    if (a->weak)
        s->is_weak = 1;
    if (a->noreturn)
        s->noreturn = 1;
    if (a->noinline)
        s->noinline = 1;
    if (a->alias)
        s->alias = a->alias;
    if (a->asmname)
        s->asmname = a->asmname;
}

/* Declare an entity with linkage, merging with earlier declarations. */
static struct symbol *declare_global(struct declr *d, struct spec *sp, struct attrs *a)
{
    struct name *n = d->name;
    struct symbol *s = n->ext, *vis = n->sym;
    int is_func = d->type->kind == TY_FUNC;
    int linkage = sp->storage == SC_STATIC ? LK_INTERN : LK_EXTERN;

    if (scope_depth == 0 && vis && vis != s && vis->scope == 0)
        fatal_at(d->loc, "'%s' redeclared as a different kind of symbol", n->text);
    if (s) {
        if (!compatible(s->type, d->type) || (s->kind == SYM_FUNC) != is_func) {
            if (s->implicit) {
                if (s->type->base != unqual(d->type->base) && !compatible(s->type, d->type))
                    warn_at(d->loc, "'%s' was implicitly declared with another type", n->text);
                s->type = d->type;
            } else {
                error_at(d->loc, "conflicting types for '%s': '%s' and '%s'", n->text,
                         type_str(s->type), type_str(d->type));
            }
        } else {
            s->type = composite(s->type, d->type);
        }
        s->implicit = 0;
        if (linkage == LK_INTERN && s->linkage == LK_EXTERN)
            error_at(d->loc, "static declaration of '%s' follows a non-static one", n->text);
        else if (linkage == LK_EXTERN && s->linkage == LK_INTERN && !is_func
                 && sp->storage != SC_EXTERN)
            error_at(d->loc, "non-static declaration of '%s' follows a static one", n->text);
    } else {
        s = new_symbol(n, is_func ? SYM_FUNC : SYM_VAR, d->type, d->loc);
        s->linkage = (uint8_t)linkage;
        s->asmname = n->text;
        s->is_static_dur = 1;
        s->is_inline = (uint8_t)is_func;
        s->scope = 0;
        n->ext = s;
        add_static(s);
    }
    if (is_func && !(sp->is_inline && sp->storage != SC_EXTERN))
        s->is_inline = 0;
    apply_symbol_attrs(s, a);
    if (scope_depth == 0) {
        if (n->sym != s)
            bind_sym(s);
    }
    return s;
}

static void init_static(struct symbol *s)       /* after '=' */
{
    struct type *t = s->type;
    struct inititem *items;
    uint32_t extra = 0;

    items = parse_initializer(&t, &extra);
    s->type = t;
    s->extra = extra;
    s->defined = 1;
    s->tentative = 0;
    if (nerrors == 0)
        s->init = static_data(items, type_size(t) + extra);
}

static void check_object_type(struct symbol *s, loc_t loc)
{
    if (!is_complete(s->type)) {
        error_at(loc, "'%s' has the incomplete type '%s'", s->name->text, type_str(s->type));
        s->type = ty_int;
    }
}

static void local_object(struct declr *d, struct spec *sp, struct attrs *a)
{
    struct name *n = d->name;
    struct symbol *s;

    if (n->sym && n->sym->scope == scope_depth)
        error_at(d->loc, "redefinition of '%s'", n->text);
    if (is_vm(d->type) && sp->storage != SC_EXTERN)
        eval_vla_sizes(d->type, d->loc);
    if (sp->storage == SC_STATIC) {
        s = anon_static(d->type, n->text);
        s->name = n;
        s->loc = d->loc;
        s->align = a->align;
        if (is_vla(d->type))
            error_at(d->loc, "variable-length array with static storage");
        bind_sym(s);
        if (accept_tok('='))
            init_static(s);
        check_object_type(s, d->loc);
        return;
    }
    s = new_local(n, d->type, d->loc);
    s->align = a->align;
    bind_sym(s);
    if (is_vla(s->type)) {
        struct stmt *st;
        func_has_vla = 1;
        if (tok.kind == '=')
            fatal_at(tok.loc, "variable-length array cannot be initialised");
        st = new_stmt(S_VLA, d->loc);
        st->sym = s;
        add_stmt(st);
        return;
    }
    if (accept_tok('=')) {
        struct type *t = s->type;
        uint32_t extra = 0;
        struct stmt *st = new_stmt(S_INIT, d->loc);
        st->sym = s;
        st->init = parse_initializer(&t, &extra);
        s->type = t;
        if (extra)
            error_at(d->loc, "initialised flexible array member in an automatic object");
        add_stmt(st);
    } else if (is_complete(s->type)) {
        struct stmt *st = new_stmt(S_INIT, d->loc);     /* marks the start of its lifetime */
        st->sym = s;
        add_stmt(st);
    }
    check_object_type(s, d->loc);
}

struct label *find_label(struct name *n, loc_t loc)
{
    struct label *l;

    for (l = labels; l; l = l->next)
        if (l->name == n)
            return l;
    l = NEW(&fnmem, struct label);
    l->name = n;
    l->loc = loc;
    l->next = labels;
    labels = l;
    return l;
}

static void old_style_params(struct type *ft)
{
    struct param *p;

    while (tok.kind != '{') {
        struct spec sp;
        if (!starts_decl())
            fatal_at(tok.loc, "expected a parameter declaration before '%s'", tok_text(&tok));
        declspecs(&sp, 1);
        while (tok.kind != ';') {
            struct declr d;
            declarator(&d, sp.type, 0);
            skip_attributes();
            for (p = ft->params; p; p = p->next)
                if (p->name == d.name)
                    break;
            if (!p)
                fatal_at(d.loc, "'%s' is not a parameter", d.name->text);
            if (p->type)
                error_at(d.loc, "parameter '%s' declared twice", d.name->text);
            p->type = adjust_param(d.type, 0);
            if (!accept_tok(','))
                break;
        }
        expect(';', "';'");
    }
    for (p = ft->params; p; p = p->next) {
        if (!p->type)
            p->type = ty_int;
        p->sym = new_local(p->name, p->type, p->loc);
        p->sym->is_param = 1;
    }
}

static void function_definition(struct declr *d, struct spec *sp, struct attrs *a)
{
    struct type *ft = d->type;
    struct symbol *s;
    struct param *p;
    struct stmt *body, *pre = NULL;
    struct label *l;

    if (ft->oldstyle && ft->params)
        old_style_params(ft);
    if (sp->storage == SC_TYPEDEF || sp->storage == SC_AUTO || sp->storage == SC_REGISTER)
        error_at(d->loc, "invalid storage class for a function");
    s = declare_global(d, sp, a);
    if (s->defined)
        error_at(d->loc, "redefinition of '%s'", s->name->text);
    s->defined = 1;
    s->loc = d->loc;
    if (ft->base->kind != TY_VOID && !is_complete(ft->base))
        error_at(d->loc, "function returns an incomplete type");
    cur_func = s;
    labels = NULL;
    func_has_vla = 0;
    enter_scope();
    cur_tail = &pre;
    for (p = ft->params; p; p = p->next) {
        if (!is_complete(p->type)) {
            error_at(p->loc, "parameter has an incomplete type");
            p->type = p->sym->type = ty_int;
        }
        if (!p->name)
            warn_at(p->loc, "unnamed parameter in a definition");
        else
            bind_sym(p->sym);
    }
    for (p = ft->params; p; p = p->next) {
        if (p->size_expr && has_effects(p->size_expr)) {
            /* int a[i++]: evaluated although the size is not used */
            struct stmt *e = new_stmt(S_EXPR, p->loc);
            e->e = p->size_expr;
            add_stmt(e);
        }
        eval_vla_sizes(p->type, p->loc);
    }
    body = parse_body();
    if (pre) {                          /* sizes of variably modified parameters */
        *cur_tail = body;
        body = new_stmt(S_BLOCK, d->loc);
        body->s = pre;
    }
    leave_scope();
    for (l = labels; l; l = l->next)
        if (!l->defined)
            error_at(l->loc, "label '%s' is not defined", l->name->text);
    if (nerrors == 0)
        s->fn = irgen(s, body, ft->params, func_has_vla);
    cur_func = NULL;
}

static void declaration(int toplevel)
{
    struct spec sp;
    loc_t loc = tok.loc;
    int first = 1;

    if (tok.kind == K_STATIC_ASSERT) {
        static_assert_decl();
        return;
    }
    declspecs(&sp, 1);
    if (accept_tok(';')) {
        if (!is_record(sp.type) && sp.type->kind != TY_ENUM)
            warn_at(loc, "declaration declares nothing");
        return;
    }
    for (;; first = 0) {
        struct declr d;
        struct attrs a = sp.attrs;
        struct symbol *s;

        declarator(&d, sp.type, 0);
        if (d.mods && d.mods->kind == D_FUNC && toplevel && first
            && (tok.kind == '{' || (starts_decl() && tok.kind != K_ATTRIBUTE))) {
            function_definition(&d, &sp, &a);
            return;
        }
        skip_attributes();
        take_attrs(&a);
        d.type = apply_mode(d.type, a.mode, d.loc);
        if (d.type->kind == TY_FUNC && tok.kind == '{') {
            if (!toplevel)
                fatal_at(tok.loc, "nested functions are not supported");
            function_definition(&d, &sp, &a);
            return;
        }
        if (d.type->kind == TY_VOID && sp.storage != SC_TYPEDEF && sp.storage != SC_EXTERN) {
            error_at(d.loc, "'%s' has type void", d.name->text);
            d.type = ty_int;
        }
        if (sp.storage == SC_TYPEDEF) {
            struct symbol *old = d.name->sym;
            if (a.align && d.type->kind != TY_FUNC) {
                struct type *t = NEW(&perm, struct type);
                *t = *d.type;
                t->ptr_cache = NULL;
                if (t->align < a.align)
                    t->align = a.align;
                d.type = t;
            }
            if (old && old->scope == scope_depth) {
                if (old->kind != SYM_TYPEDEF || !compatible(old->type, d.type))
                    error_at(d.loc, "conflicting declaration of '%s'", d.name->text);
            } else {
                if (scope_depth > 0)
                    eval_vla_sizes(d.type, d.loc);
                bind_sym(new_symbol(d.name, SYM_TYPEDEF, d.type, d.loc));
            }
        } else if (toplevel) {
            if (sp.storage == SC_AUTO || sp.storage == SC_REGISTER)
                error_at(d.loc, "invalid storage class at file scope");
            s = declare_global(&d, &sp, &a);
            if (tok.kind == '=') {
                if (s->kind == SYM_FUNC)
                    fatal_at(tok.loc, "function '%s' is initialised like a variable", d.name->text);
                if (s->defined)
                    error_at(d.loc, "redefinition of '%s'", d.name->text);
                next();
                init_static(s);
            } else if (s->kind == SYM_VAR && sp.storage != SC_EXTERN && !s->defined) {
                s->tentative = 1;
            }
        } else if (d.type->kind == TY_FUNC || sp.storage == SC_EXTERN) {
            struct symbol *g, *old = d.name->sym;
            struct spec esp = sp;
            if (esp.storage == SC_NONE || esp.storage == SC_REGISTER)
                esp.storage = SC_EXTERN;
            if (old && old->scope == scope_depth && !old->global)
                error_at(d.loc, "redefinition of '%s'", d.name->text);
            if (tok.kind == '=')
                fatal_at(tok.loc, "extern declaration in a block has an initialiser");
            g = declare_global(&d, &esp, &a);
            s = new_symbol(d.name, g->kind, d.type, d.loc);
            s->global = g;
            s->linkage = g->linkage;
            if (old && (old == g || old->global == g) && compatible(old->type, d.type))
                s->type = composite(old->type, d.type);     /* 6.2.7p4 */
            bind_sym(s);
        } else {
            local_object(&d, &sp, &a);
        }
        if (!accept_tok(','))
            break;
        skip_attributes();
        take_attrs(&sp.attrs);
    }
    expect(';', "',' or ';'");
}

void local_declaration(void)
{
    declaration(0);
}

static void skip_toplevel_asm(void)
{
    loc_t loc = tok.loc;

    next();
    if (tok.kind != '(')
        fatal_at(tok.loc, "expected '(' after asm");
    skip_parens();
    accept_tok(';');
    error_at(loc, "file-scope asm is not supported");
}

void parse_unit(void)
{
    struct symbol *s;

    while (tok.kind != T_EOF) {
        if (tok.kind == ';')
            next();
        else if (tok.kind == K_ASM)
            skip_toplevel_asm();
        else
            declaration(1);
        arena_reset(&fnmem);
    }
    for (s = statics; s; s = s->all_next)
        if (s->tentative && !s->defined) {
            if (s->type->kind == TY_ARRAY && !s->type->complete && is_complete(s->type->base)) {
                warn_at(s->loc, "array '%s' assumed to have one element", s->name->text);
                s->type = array_of(s->type->base, 1, 1);
            }
            if (!is_complete(s->type))
                error_at(s->loc, "'%s' has an incomplete type", s->name->text);
            s->defined = 1;
        }
}
