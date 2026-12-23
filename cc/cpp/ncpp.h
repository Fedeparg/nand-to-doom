/* ncpp: a C99 preprocessor written in N2D-C (translation phases 1-4).
 * Only stdio, stdlib, string and ctype are used, and nothing depends on the
 * host's integer sizes. */
#ifndef NCPP_H
#define NCPP_H

#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Macro Macro;

/* Every token spelling is interned once; identifiers carry their macro. */
typedef struct Sym {
    struct Sym *next;
    Macro *macro;
    uint32_t hash;
    uint32_t len;
    char name[]; /* NUL terminated; never contains NUL itself */
} Sym;

enum {
    TK_EOF,
    TK_EOL, /* end of a directive line */
    TK_IDENT,
    TK_NUM,
    TK_CHAR,
    TK_STR,
    TK_PUNCT,
    TK_OTHER,      /* stray character or unmatched quote */
    TK_PLACEMARKER /* only exists during macro substitution */
};

enum {
    TF_BOL = 1,      /* first token of its logical line */
    TF_SPACE = 2,    /* preceded by white space */
    TF_NOEXPAND = 4, /* "painted blue": never macro expand again */
    TF_FILE = 8,     /* taken straight from a file, not from an expansion */
    TF_REPLACED = 16, /* part of a replacement list after substitution */
    TF_AFTERGONE = 32 /* something before it expanded to nothing */
};

typedef struct Tok {
    Sym *s;
    int line; /* physical line in the current file */
    unsigned char kind;
    unsigned char flags;
} Tok;

typedef struct TokVec {
    Tok *v;
    int n, cap;
} TokVec;

enum { BI_NONE, BI_FILE, BI_LINE };

struct Macro {
    int funclike;
    int variadic; /* last parameter collects the rest of the arguments */
    int nparams;
    int builtin;
    int disabled; /* number of active expansions */
    Sym **params;
    Tok *body;
    int *param_of; /* for each body token: parameter index or -1 */
    int nbody;
};

/* ---- util.c ---- */
void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
Sym *intern(const char *s, size_t len);
Sym *intern_cstr(const char *s);
void tv_push(TokVec *v, Tok t);
void tv_free(TokVec *v);

typedef struct StrBuf {
    char *s;
    size_t n, cap;
} StrBuf;
void sb_add(StrBuf *b, const char *s, size_t n);
void sb_puts(StrBuf *b, const char *s);
void sb_putc(StrBuf *b, int c);
void sb_quoted(StrBuf *b, const char *s); /* "s" with \ and " escaped */

extern int error_count;
void diag_at(int line, int is_error, const char *msg, const char *arg);
void error_at(int line, const char *msg, const char *arg);
void warn_at(int line, const char *msg, const char *arg);
void fatal_at(int line, const char *msg, const char *arg);

/* ---- lex.c ---- */
typedef struct Source {
    char *buf; /* after phases 1 and 2, NUL terminated */
    size_t len, pos;
    size_t *splices; /* offsets in buf where a line splice was removed */
    size_t nsplice, isplice;
    int line;
    int bol;
    int unterminated_comment;
} Source;

extern int asm_mode;
void source_init(Source *src, const char *data, size_t len);
void source_free(Source *src);
/* Next preprocessing token. With in_directive set, a newline is not consumed
 * and yields TK_EOL. */
void lex_token(Source *src, Tok *t, int in_directive);
/* Header name right after #include: returns 1 and fills name/angled. */
int lex_header_name(Source *src, StrBuf *name, int *angled);
/* Length of the first token of the NUL-terminated string s (0: a comment). */
size_t lex_span(const char *s, int *kind);

/* ---- macro.c ---- */
extern int if_mode; /* handle the "defined" operator */
void macro_define(TokVec *line, int lineno);
void macro_undef(Sym *name, int lineno);
/* #pragma push_macro("name") / pop_macro: returns 1 if the line was one. */
int macro_stack_pragma(const Tok *t, int n);
void macro_builtin(const char *name, int builtin);
void next_expanded(Tok *t);
/* Fully macro expand a token list in isolation. */
void expand_list(const Tok *in, int n, TokVec *out);
int is_punct(const Tok *t, const char *p);
int is_hash(const Tok *t);

/* ---- expr.c ---- */
int eval_condition(TokVec *line, int lineno); /* tokens not yet expanded */

/* ---- directive.c ---- */
typedef struct SearchPath {
    const char *dir;
    int system;
} SearchPath;

typedef struct PathList {
    SearchPath *v;
    int n, cap;
} PathList;

extern PathList user_paths, system_paths;

int push_file(const char *path, int system, int lineno); /* 0 if unreadable */
void push_buffer(const char *name, const char *data);
void pop_file(void);
int include_depth(void);
/* Next token of the current file, processing directives on the way. */
void file_token(Tok *t);
int file_peek_lparen(void);
const char *file_name(void); /* presumed name (#line aware) */
int file_line_delta(void);
int file_is_system(void);
void do_include(const char *name, int angled, int lineno);
void add_dependency(const char *path, int system);
void write_dependencies(FILE *f, const char *target, int no_system, int phony);
void pragma_once_current(void);

/* ---- output.c ---- */
extern int no_line_markers;
extern FILE *out_file; /* NULL: discard */
void out_token(const Tok *t);
void out_marker(int line, int flag); /* flag: 0, 1 (enter) or 2 (return) */
/* A line passed through: "#pragma ..." or "#ident ...". */
void out_pragma(const char *directive, const Tok *t, int n, int lineno);
void out_finish(void);

#endif
