/* Statements. */
#include <string.h>
#include "ncc1.h"

struct stmt **cur_tail;

static int loop_depth, switch_depth;
static struct stmt *cur_switch;

static void statement(void);

struct stmt *new_stmt(int kind, loc_t loc)
{
    struct stmt *s = NEW(&fnmem, struct stmt);

    s->kind = (uint8_t)kind;
    s->loc = loc;
    return s;
}

/* Parse one statement into a list of its own. */
static struct stmt *sub_statement(void)
{
    struct stmt *head = NULL, **save = cur_tail, *b;
    loc_t loc = tok.loc;

    cur_tail = &head;
    enter_scope();                      /* C99 6.8.5p5: bodies are blocks */
    statement();
    leave_scope();
    cur_tail = save;
    if (head && !head->next)
        return head;
    b = new_stmt(S_BLOCK, loc);
    b->s = head;
    return b;
}

struct stmt *compound_stmt(int new_scope)       /* at '{' */
{
    struct stmt *b = new_stmt(S_BLOCK, tok.loc), **save = cur_tail;

    expect('{', "'{'");
    cur_tail = &b->s;
    if (new_scope)
        enter_scope();
    while (tok.kind == K_LABEL) {               /* __label__ a, b; */
        do
            next();
        while (tok.kind != ';' && tok.kind != T_EOF);
        next();
    }
    while (tok.kind != '}') {
        if (tok.kind == T_EOF)
            fatal_at(tok.loc, "unexpected end of file in a function body");
        if (tok.kind == K_EXTENSION) {
            /* __extension__ may precede a declaration or an expression */
            struct token *p = peek();
            if (starts_type(p) || p->kind == K_TYPEDEF || p->kind == K_STATIC
                || p->kind == K_EXTERN) {
                local_declaration();
                continue;
            }
        }
        if (starts_decl())
            local_declaration();
        else
            statement();
    }
    if (new_scope)
        leave_scope();
    next();
    cur_tail = save;
    return b;
}

struct stmt *stmt_expr_body(struct type **t)
{
    struct stmt *b = compound_stmt(1), *s;

    *t = ty_void;
    for (s = b->s; s && s->next; s = s->next)
        ;
    while (s && s->kind == S_LABEL && s->s)
        s = s->s;
    if (s && s->kind == S_EXPR && s->e) {
        s->e = rvalue(s->e);
        *t = s->e->type;
    }
    return b;
}

static struct node *paren_cond(const char *what)
{
    struct node *e;

    expect('(', "'('");
    e = cond_value(expr(), what);
    expect(')', "')'");
    return e;
}

static void for_statement(loc_t loc)
{
    struct stmt *f = new_stmt(S_FOR, loc), *b = new_stmt(S_BLOCK, loc), **save = cur_tail;

    next();
    expect('(', "'('");
    cur_tail = &b->s;
    enter_scope();
    if (tok.kind == ';') {
        next();
    } else if (starts_decl()) {
        local_declaration();
    } else {
        struct stmt *s = new_stmt(S_EXPR, tok.loc);
        s->e = expr();
        add_stmt(s);
        expect(';', "';'");
    }
    if (tok.kind != ';')
        f->e = cond_value(expr(), "loop condition");
    expect(';', "';'");
    if (tok.kind != ')')
        f->e2 = rvalue(expr());
    expect(')', "')'");
    loop_depth++;
    f->s = sub_statement();
    loop_depth--;
    leave_scope();
    add_stmt(f);
    cur_tail = save;
    add_stmt(b);
}

static void case_label(loc_t loc)
{
    struct stmt *s = new_stmt(S_CASE, loc), *c;
    int is_default = tok.kind == K_DEFAULT;

    next();
    s->is_default = (uint8_t)is_default;
    if (!is_default) {
        struct type *t;
        s->lo = s->hi = const_int("case label", &t);
        if (accept_tok(T_ELLIPSIS))
            s->hi = const_int("case label", &t);
    }
    expect(':', "':'");
    if (!cur_switch) {
        error_at(loc, "case label outside a switch");
    } else {
        struct type *t = cur_switch->type;
        s->lo = trunc_int(t, s->lo);
        s->hi = trunc_int(t, s->hi);
        for (c = cur_switch->cases; c; c = c->case_next) {
            if (is_default ? c->is_default
                           : !c->is_default && s->lo == c->lo) {
                error_at(loc, "duplicate case label");
                break;
            }
        }
        if (!is_default
            && raw_binary(N_GT, ty_int, mk_num(t, s->lo, loc), mk_num(t, s->hi, loc), loc)->val) {
            warn_at(loc, "empty case range");
            s->hi = s->lo - 1;          /* matches nothing: see irgen */
        }
        s->case_next = cur_switch->cases;
        cur_switch->cases = s;
    }
    add_stmt(s);
}

static void switch_statement(loc_t loc)
{
    struct stmt *s = new_stmt(S_SWITCH, loc), *save = cur_switch;
    struct node *e;

    next();
    expect('(', "'('");
    e = rvalue(expr());
    if (!is_integer(e->type)) {
        if (e->op != N_ERROR)
            error_at(loc, "switch on the non-integer type '%s'", type_str(e->type));
        e = mk_num(ty_int, 0, loc);
    }
    expect(')', "')'");
    s->e = mk_unary(N_ADD, e, loc);     /* integer promotions */
    s->type = s->e->type;
    cur_switch = s;
    switch_depth++;
    s->s = sub_statement();
    switch_depth--;
    cur_switch = save;
    add_stmt(s);
}

/* An empty template only moves operands: outputs tied to an input ("0") get its value. */
static void asm_operands(void)
{
    struct node *out[10], *e;
    int nout = 0, input;

    for (input = 0; input < 2 && tok.kind == ':'; input++) {
        next();
        while (tok.kind == '[' || tok.kind == T_STRING) {
            loc_t loc = tok.loc;
            struct stmt *s = new_stmt(S_EXPR, loc);
            int tie = -1;
            if (accept_tok('[')) {
                next();
                expect(']', "']'");
            }
            if (tok.kind != T_STRING)
                fatal_at(tok.loc, "expected a constraint string");
            if (tok.len > 0 && tok.str[0] >= '0' && tok.str[0] <= '9')
                tie = tok.str[0] - '0';
            next();
            expect('(', "'('");
            e = expr();
            expect(')', "')'");
            if (input) {
                e = rvalue(e);
                s->e = tie >= 0 && tie < nout ? mk_assign(out[tie], mk_cast(e, out[tie]->type), loc) : e;
            } else {
                if (nout == 10)
                    fatal_at(loc, "too many asm operands");
                out[nout++] = e;
                s->e = has_effects(e) && e->lval ? mk_cast(mk_addr(e, loc), ty_void) : NULL;
            }
            if (s->e)
                add_stmt(s);
            if (!accept_tok(','))
                break;
        }
    }
}

static void asm_statement(loc_t loc)
{
    int depth = 0, empty = 1;

    next();
    while (tok.kind == K_VOLATILE || tok.kind == K_GOTO || tok.kind == K_INLINE)
        next();
    expect('(', "'('");
    if (tok.kind == T_STRING && tok.len > 0)
        empty = 0;
    if (empty && tok.kind == T_STRING) {
        next();
        asm_operands();
    }
    for (;;) {                          /* clobbers, or everything */
        if (tok.kind == '(')
            depth++;
        else if (tok.kind == ')' && depth-- == 0)
            break;
        else if (tok.kind == T_EOF)
            fatal_at(loc, "unexpected end of file in asm");
        next();
    }
    next();
    expect(';', "';'");
    if (!empty)
        error_at(loc, "inline assembly is not supported");
}

static void return_statement(loc_t loc)
{
    struct stmt *s = new_stmt(S_RETURN, loc);
    struct type *t = cur_func->type->base;

    next();
    if (tok.kind != ';') {
        struct node *e = rvalue(expr());
        if (t->kind == TY_VOID) {
            if (e->type->kind != TY_VOID)
                warn_at(loc, "return with a value in a function returning void");
            s->e = mk_cast(e, ty_void);
        } else if (e->type->kind == TY_VOID && e->op != N_ERROR) {
            error_at(loc, "void value returned from '%s'", cur_func->name->text);
        } else {
            s->e = convert_assign(e, t, "return", loc);
        }
    } else if (t->kind != TY_VOID) {
        warn_at(loc, "return without a value");
    }
    expect(';', "';'");
    add_stmt(s);
}

/* Returns 1 after a label: the labelled statement follows (a loop, not recursion, because
 * there may be thousands of case labels). */
static int statement_or_label(void)
{
    loc_t loc = tok.loc;
    struct stmt *s;

    switch (tok.kind) {
    case '{':
        add_stmt(compound_stmt(1));
        return 0;
    case ';':
        next();
        return 0;
    case K_IF:
        next();
        s = new_stmt(S_IF, loc);
        s->e = paren_cond("if condition");
        s->s = sub_statement();
        if (accept_tok(K_ELSE))
            s->s2 = sub_statement();
        add_stmt(s);
        return 0;
    case K_WHILE:
        next();
        s = new_stmt(S_WHILE, loc);
        s->e = paren_cond("loop condition");
        loop_depth++;
        s->s = sub_statement();
        loop_depth--;
        add_stmt(s);
        return 0;
    case K_DO:
        next();
        s = new_stmt(S_DO, loc);
        loop_depth++;
        s->s = sub_statement();
        loop_depth--;
        expect(K_WHILE, "'while'");
        s->e = paren_cond("loop condition");
        expect(';', "';'");
        add_stmt(s);
        return 0;
    case K_FOR:
        for_statement(loc);
        return 0;
    case K_SWITCH:
        switch_statement(loc);
        return 0;
    case K_CASE: case K_DEFAULT:
        case_label(loc);
        break;                          /* the labelled statement follows */
    case K_BREAK:
        next();
        if (!loop_depth && !switch_depth)
            error_at(loc, "break outside a loop or switch");
        else
            add_stmt(new_stmt(S_BREAK, loc));
        expect(';', "';'");
        return 0;
    case K_CONTINUE:
        next();
        if (!loop_depth)
            error_at(loc, "continue outside a loop");
        else
            add_stmt(new_stmt(S_CONTINUE, loc));
        expect(';', "';'");
        return 0;
    case K_GOTO:
        next();
        if (tok.kind == '*')
            fatal_at(loc, "computed goto is not supported");
        if (tok.kind != T_IDENT)
            fatal_at(tok.loc, "expected a label name");
        s = new_stmt(S_GOTO, loc);
        s->label = find_label(tok.name, loc);
        s->label->used = 1;
        next();
        expect(';', "';'");
        add_stmt(s);
        return 0;
    case K_RETURN:
        return_statement(loc);
        return 0;
    case K_ASM:
        asm_statement(loc);
        return 0;
    default:
        if (tok.kind == T_IDENT && peek()->kind == ':') {
            s = new_stmt(S_LABEL, loc);
            s->label = find_label(tok.name, loc);
            if (s->label->defined)
                error_at(loc, "label '%s' is defined twice", tok.name->text);
            s->label->defined = 1;
            next();
            next();
            if (tok.kind == K_ATTRIBUTE)
                skip_attributes();
            add_stmt(s);
            break;
        }
        s = new_stmt(S_EXPR, loc);
        s->e = rvalue(expr());
        add_stmt(s);
        expect(';', "';'");
        return 0;
    }
    return 1;
}

static void statement(void)
{
    nest_in(tok.loc);
    while (statement_or_label()) {
        /* extension: a declaration or the end of the block may follow a label */
        if (tok.kind == '}')
            break;
        if (starts_decl()) {
            local_declaration();
            break;
        }
    }
    nest_out();
}

struct stmt *parse_body(void)
{
    loop_depth = switch_depth = 0;
    cur_switch = NULL;
    if (tok.kind != '{')
        fatal_at(tok.loc, "expected a function body before '%s'", tok_text(&tok));
    return compound_stmt(0);            /* parameters share the outermost scope */
}
