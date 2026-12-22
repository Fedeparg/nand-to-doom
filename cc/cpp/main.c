/* ncpp: command line, predefined macros and the output loop. */
#include "ncpp.h"

typedef struct Options {
    const char *input, *output, *depfile, *target;
    int deps_only, deps_side, no_system_deps, phony, nostdinc, hosted;
    StrBuf defines; /* -D and -U as directives, in command line order */
    const char **includes;
    int nincludes;
} Options;

static const char usage[] =
    "usage: ncpp [-I dir] [-isystem dir] [-D name[=val]] [-U name] [-include file]\n"
    "            [-nostdinc] [-ffreestanding] [-x c|assembler-with-cpp] [-P] [-o out]\n"
    "            [-M|-MM|-MD|-MMD] [-MF file] [-MT target] [-MP] file\n";

static void bad_usage(const char *msg, const char *arg) {
    fprintf(stderr, "ncpp: error: %s%s%s\n%s", msg, arg ? " " : "", arg ? arg : "", usage);
    exit(1);
}

static void add_path(PathList *l, const char *dir, int system) {
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 8;
        l->v = xrealloc(l->v, (size_t)l->cap * sizeof *l->v);
    }
    l->v[l->n].dir = dir;
    l->v[l->n].system = system;
    l->n++;
}

static void add_define(StrBuf *b, const char *arg) {
    const char *eq = strchr(arg, '=');
    sb_puts(b, "#define ");
    if (eq) {
        sb_add(b, arg, (size_t)(eq - arg));
        sb_putc(b, ' ');
        for (eq++; *eq; eq++)
            sb_putc(b, *eq == '\n' ? ' ' : *eq);
    } else {
        sb_puts(b, arg);
        sb_puts(b, " 1");
    }
    sb_putc(b, '\n');
}

/* Value of an option given as "-Xvalue" or "-X value". */
static const char *option_value(int argc, char **argv, int *i, size_t prefix) {
    if (argv[*i][prefix])
        return argv[*i] + prefix;
    if (*i + 1 >= argc)
        bad_usage("missing argument to", argv[*i]);
    return argv[++*i];
}

static void parse_args(Options *o, int argc, char **argv) {
    int i, lang = -1;

    o->includes = xmalloc((size_t)argc * sizeof *o->includes);
    o->hosted = 1;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) {
            if (o->input)
                bad_usage("more than one input file:", a);
            o->input = a;
        } else if (!strncmp(a, "-I", 2)) {
            add_path(&user_paths, option_value(argc, argv, &i, 2), 0);
        } else if (!strcmp(a, "-isystem")) {
            add_path(&system_paths, option_value(argc, argv, &i, 8), 1);
        } else if (!strcmp(a, "-include")) {
            o->includes[o->nincludes++] = option_value(argc, argv, &i, 8);
        } else if (!strncmp(a, "-D", 2)) {
            add_define(&o->defines, option_value(argc, argv, &i, 2));
        } else if (!strncmp(a, "-U", 2)) {
            sb_puts(&o->defines, "#undef ");
            sb_puts(&o->defines, option_value(argc, argv, &i, 2));
            sb_putc(&o->defines, '\n');
        } else if (!strncmp(a, "-o", 2)) {
            o->output = option_value(argc, argv, &i, 2);
        } else if (!strncmp(a, "-x", 2)) {
            const char *v = option_value(argc, argv, &i, 2);
            if (!strcmp(v, "assembler-with-cpp"))
                lang = 1;
            else if (!strcmp(v, "c"))
                lang = 0;
            else
                bad_usage("unknown language", v);
        } else if (!strcmp(a, "-nostdinc")) {
            o->nostdinc = 1;
        } else if (!strcmp(a, "-P")) {
            no_line_markers = 1;
        } else if (!strcmp(a, "-M") || !strcmp(a, "-MM")) {
            o->deps_only = 1;
            o->no_system_deps = a[2] == 'M';
        } else if (!strcmp(a, "-MD") || !strcmp(a, "-MMD")) {
            o->deps_side = 1;
            o->no_system_deps = a[2] == 'M';
        } else if (!strncmp(a, "-MF", 3)) {
            o->depfile = option_value(argc, argv, &i, 3);
        } else if (!strncmp(a, "-MT", 3)) {
            o->target = option_value(argc, argv, &i, 3);
        } else if (!strcmp(a, "-MP")) {
            o->phony = 1;
        } else if (!strcmp(a, "-ffreestanding")) {
            o->hosted = 0;
        } else if (!strncmp(a, "-std=", 5) || !strcmp(a, "-E") || !strcmp(a, "-w")) {
            /* accepted and ignored */
        } else {
            bad_usage("unknown option", a);
        }
    }
    if (!o->input)
        bad_usage("no input file", NULL);
    if (lang < 0) {
        size_t n = strlen(o->input);
        lang = n > 2 && !strcmp(o->input + n - 2, ".S");
    }
    asm_mode = lang;
}

/* __DATE__ and __TIME__ come from SOURCE_DATE_EPOCH, else from the epoch
 * itself: builds are reproducible and there is no clock here. */
static void date_and_time(StrBuf *b) {
    static const char *const months = "JanFebMarAprMayJunJulAugSepOctNovDec";
    static const int days_in[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const char *env = getenv("SOURCE_DATE_EPOCH");
    uint64_t t = 0, days, secs;
    int year = 1970, month = 0;
    char line[80];

    if (env && *env) {
        const char *p;
        for (p = env; *p; p++) {
            if (!isdigit((unsigned char)*p) || t > 253402300799u / 10)
                bad_usage("invalid SOURCE_DATE_EPOCH:", env);
            t = t * 10 + (uint64_t)(*p - '0');
        }
        if (t > 253402300799u)
            bad_usage("invalid SOURCE_DATE_EPOCH:", env);
    }
    days = t / 86400;
    secs = t % 86400;
    for (;;) {
        int leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
        unsigned len = leap ? 366 : 365;
        if (days < len)
            break;
        days -= len;
        year++;
    }
    for (month = 0; month < 11; month++) {
        int leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
        unsigned len = (unsigned)days_in[month] + (month == 1 && leap);
        if (days < len)
            break;
        days -= len;
    }
    sprintf(line, "#define __DATE__ \"%.3s %2d %d\"\n", months + 3 * month, (int)days + 1, year);
    sb_puts(b, line);
    sprintf(line, "#define __TIME__ \"%02d:%02d:%02d\"\n", (int)(secs / 3600),
            (int)(secs / 60 % 60), (int)(secs % 60));
    sb_puts(b, line);
}

/* Run the directives of a buffer of our own; it produces no tokens. */
static void run_buffer(const char *name, const char *text) {
    Tok t;
    int saved = asm_mode;
    asm_mode = 0;
    push_buffer(name, text);
    for (;;) {
        next_expanded(&t);
        if (t.kind == TK_EOF)
            break;
    }
    pop_file();
    asm_mode = saved;
}

static void predefine(const Options *o) {
    StrBuf b = {NULL, 0, 0};

    macro_builtin("__FILE__", BI_FILE);
    macro_builtin("__LINE__", BI_LINE);
    sb_puts(&b, "#define __STDC__ 1\n#define __STDC_VERSION__ 199901L\n");
    sb_puts(&b, o->hosted ? "#define __STDC_HOSTED__ 1\n" : "#define __STDC_HOSTED__ 0\n");
    sb_puts(&b, "#define __riscv 1\n#define __riscv_xlen 32\n#define __ILP32__ 1\n"
                "#define __n2d__ 1\n#define __CHAR_UNSIGNED__ 1\n");
    if (asm_mode)
        sb_puts(&b, "#define __ASSEMBLER__ 1\n");
    date_and_time(&b);
    run_buffer("<built-in>", b.s);
    free(b.s);
    if (o->defines.n) {
        run_buffer("<command-line>", o->defines.s);
    }
}

static void handle_pragma_operator(const Tok *op) {
    Tok open, str, close, t;
    Source src;
    TokVec line = {NULL, 0, 0};
    StrBuf b = {NULL, 0, 0};
    const char *p;

    next_expanded(&open);
    if (!is_punct(&open, "("))
        goto bad;
    next_expanded(&str);
    if (str.kind != TK_STR)
        goto bad;
    next_expanded(&close);
    if (!is_punct(&close, ")"))
        goto bad;
    sb_add(&b, "", 0);
    for (p = strchr(str.s->name, '"') + 1; p < str.s->name + str.s->len - 1; p++) {
        if (*p == '\\' && (p[1] == '\\' || p[1] == '"'))
            p++;
        sb_putc(&b, *p);
    }
    source_init(&src, b.s, b.n);
    for (;;) {
        lex_token(&src, &t, 0);
        if (t.kind == TK_EOF)
            break;
        tv_push(&line, t);
    }
    source_free(&src);
    if (line.n == 1 && !strcmp(line.v[0].s->name, "once"))
        pragma_once_current();
    else if (!macro_stack_pragma(line.v, line.n))
        out_pragma("pragma", line.v, line.n, op->line);
    tv_free(&line);
    free(b.s);
    return;
bad:
    error_at(op->line, "_Pragma takes a parenthesized string literal", NULL);
}

static void preprocess(const Options *o) {
    Tok t;
    int i;

    if (!push_file(o->input, 0, 0))
        fatal_at(0, "cannot read", o->input);
    out_marker(1, 0);
    add_dependency(o->input, 0);
    /* -include files are processed before the first line, last one first
     * on the stack so that they run in command line order. */
    for (i = o->nincludes - 1; i >= 0; i--) {
        const char *name = o->includes[i];
        FILE *f = fopen(name, "rb"); /* the working directory first */
        if (f) {
            fclose(f);
            StrBuf path = {NULL, 0, 0};
            sb_puts(&path, name[0] == '/' ? "" : "./"); /* as GCC names it */
            sb_puts(&path, name);
            add_dependency(path.s, 0);
            if (!push_file(path.s, 0, 0))
                fatal_at(0, "cannot read", name);
            out_marker(1, 1);
            free(path.s);
        } else {
            do_include(name, 1, 0);
        }
    }
    for (;;) {
        next_expanded(&t);
        if (t.kind == TK_EOF) {
            int depth = include_depth();
            if (depth == 1)
                break;
            pop_file();
            out_marker(1, 2); /* only -include files are left here */
            continue;
        }
        if (t.kind == TK_IDENT && !strcmp(t.s->name, "_Pragma"))
            handle_pragma_operator(&t);
        else
            out_token(&t);
    }
    pop_file();
    out_finish();
}

static char *default_target(const Options *o) {
    const char *base = strrchr(o->input, '/');
    const char *dot;
    size_t n;
    char *t;

    if (o->deps_side && o->output)
        return xstrdup(o->output);
    base = base ? base + 1 : o->input;
    dot = strrchr(base, '.');
    n = dot ? (size_t)(dot - base) : strlen(base);
    t = xmalloc(n + 3);
    memcpy(t, base, n);
    strcpy(t + n, ".o");
    return t;
}

/* file.i -> file.d */
static char *default_depfile(const Options *o) {
    const char *from = o->output ? o->output : o->input;
    const char *slash = strrchr(from, '/');
    const char *dot = strrchr(from, '.');
    size_t n;
    char *d;

    if (!o->output && slash)
        from = slash + 1;
    n = dot && (!slash || dot > slash) ? (size_t)(dot - from) : strlen(from);
    d = xmalloc(n + 3);
    memcpy(d, from, n);
    strcpy(d + n, ".d");
    return d;
}

static void emit_dependencies(const Options *o, const char *path) {
    char *target = o->target ? xstrdup(o->target) : default_target(o);
    FILE *f = path ? fopen(path, "w") : stdout;
    if (!f)
        fatal_at(0, "cannot write", path);
    write_dependencies(f, target, o->no_system_deps, o->phony);
    if (ferror(f) || (path && fclose(f)))
        fatal_at(0, "error writing", path);
    free(target);
}

int main(int argc, char **argv) {
    Options o;

    memset(&o, 0, sizeof o);
    parse_args(&o, argc, argv);
#ifdef NCPP_SYSTEM_INCLUDE
    if (!o.nostdinc)
        add_path(&system_paths, NCPP_SYSTEM_INCLUDE, 1);
#endif
    predefine(&o);

    if (!o.deps_only) {
        out_file = stdout;
        if (o.output && strcmp(o.output, "-")) {
            out_file = fopen(o.output, "w");
            if (!out_file)
                fatal_at(0, "cannot write", o.output);
        }
    }
    preprocess(&o);

    if (out_file) {
        int bad = fflush(out_file) || ferror(out_file);
        if (out_file != stdout)
            bad |= fclose(out_file);
        if (bad)
            fatal_at(0, "error writing output", NULL);
    }
    if (o.deps_only) {
        const char *path = o.depfile ? o.depfile : o.output;
        emit_dependencies(&o, path);
    } else if (o.deps_side && !error_count) {
        char *d = o.depfile ? xstrdup(o.depfile) : default_depfile(&o);
        emit_dependencies(&o, d);
        free(d);
    }
    if (error_count && o.output && !o.deps_only && strcmp(o.output, "-"))
        remove(o.output);
    return error_count ? 1 : 0;
}
