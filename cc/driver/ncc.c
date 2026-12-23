/* ncc: compiler driver with a GCC-like command line. Runs ncpp, ncc1, nas and
 * nld. Each stage can be replaced by its GNU counterpart (a bootstrap crutch):
 *
 *   NCC_TOOLCHAIN=gnu|n2d            all stages except the compiler proper
 *   NCC_CPP= NCC_CC1= NCC_AS= NCC_LD=  gnu, n2d or the path of a program
 *
 * Without a choice, our tool is used if it is installed next to ncc and the GNU
 * one otherwise. GNU binutils run through tools/dk (NCC_DK overrides its path).
 * NCC_SYSROOT: directory holding include/ and lib/. -v shows the commands. */
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

struct list {
    char **v;
    int n, cap;
};

enum stage { ST_CPP, ST_CC1, ST_AS, ST_LD, NSTAGES };

static char *bindir;                    /* directory of this program */
static int verbose;
static struct list temps;

/* What the compiler promises to the program, whatever the preprocessor. */
static const char *const predefined[] = {
    "-D__ncc__=1", "-D__riscv=1", "-D__riscv_xlen=32", "-D__riscv_mul=1", "-D__riscv_div=1",
    "-D__riscv_muldiv=1", "-D__riscv_atomic=1", "-D__riscv_float_abi_soft=1",
    "-D__CHAR_UNSIGNED__=1", "-D__CHAR_BIT__=8", "-D__ILP32__=1", "-D_ILP32=1",
    "-D__SIZEOF_SHORT__=2", "-D__SIZEOF_INT__=4", "-D__SIZEOF_LONG__=4",
    "-D__SIZEOF_LONG_LONG__=8", "-D__SIZEOF_POINTER__=4", "-D__SIZEOF_FLOAT__=4",
    "-D__SIZEOF_DOUBLE__=8", "-D__SIZEOF_LONG_DOUBLE__=8", "-D__SIZEOF_SIZE_T__=4",
    "-D__SIZEOF_WCHAR_T__=4", "-D__SIZEOF_PTRDIFF_T__=4",
    "-D__SCHAR_MAX__=127", "-D__SHRT_MAX__=32767", "-D__INT_MAX__=2147483647",
    "-D__LONG_MAX__=2147483647L", "-D__LONG_LONG_MAX__=9223372036854775807LL",
    "-D__SIZE_TYPE__=unsigned int", "-D__PTRDIFF_TYPE__=int", "-D__WCHAR_TYPE__=int",
    "-D__WINT_TYPE__=unsigned int", "-D__INTPTR_TYPE__=int", "-D__UINTPTR_TYPE__=unsigned int",
    "-D__INT8_TYPE__=signed char", "-D__INT16_TYPE__=short int", "-D__INT32_TYPE__=long int",
    "-D__INT64_TYPE__=long long int", "-D__UINT8_TYPE__=unsigned char",
    "-D__UINT16_TYPE__=short unsigned int", "-D__UINT32_TYPE__=long unsigned int",
    "-D__UINT64_TYPE__=long long unsigned int", "-D__INTMAX_TYPE__=long long int",
    "-D__UINTMAX_TYPE__=long long unsigned int",
    "-D__ORDER_LITTLE_ENDIAN__=1234", "-D__ORDER_BIG_ENDIAN__=4321", "-D__BYTE_ORDER__=1234",
    "-D__FLOAT_WORD_ORDER__=1234",
    "-D__FLT_RADIX__=2", "-D__FLT_MANT_DIG__=24", "-D__DBL_MANT_DIG__=53",
    "-D__LDBL_MANT_DIG__=53", "-D__FLT_DIG__=6", "-D__DBL_DIG__=15", "-D__LDBL_DIG__=15",
    "-D__FLT_MIN_EXP__=(-125)", "-D__FLT_MAX_EXP__=128", "-D__DBL_MIN_EXP__=(-1021)",
    "-D__DBL_MAX_EXP__=1024", "-D__LDBL_MIN_EXP__=(-1021)", "-D__LDBL_MAX_EXP__=1024",
    "-D__FLT_MIN_10_EXP__=(-37)", "-D__FLT_MAX_10_EXP__=38", "-D__DBL_MIN_10_EXP__=(-307)",
    "-D__DBL_MAX_10_EXP__=308",
    "-D__FLT_MAX__=3.40282346638528859811704183484516925e+38F",
    "-D__FLT_MIN__=1.17549435082228750796873653722224568e-38F",
    "-D__FLT_EPSILON__=1.19209289550781250000000000000000000e-7F",
    "-D__DBL_MAX__=1.79769313486231570814527423731704357e+308",
    "-D__DBL_MIN__=2.22507385850720138309023271733240406e-308",
    "-D__DBL_EPSILON__=2.22044604925031308084726333618164062e-16",
    "-D__LDBL_MAX__=1.79769313486231570814527423731704357e+308L",
    "-D__LDBL_MIN__=2.22507385850720138309023271733240406e-308L",
    "-D__LDBL_EPSILON__=2.22044604925031308084726333618164062e-16L"
};

static void die(const char *what, const char *arg)
{
    fprintf(stderr, "ncc: error: %s%s%s\n", what, arg ? " " : "", arg ? arg : "");
    while (temps.n > 0)
        remove(temps.v[--temps.n]);
    exit(1);
}

static void *grow(void *p, size_t n)
{
    p = realloc(p, n);
    if (!p)
        die("out of memory", NULL);
    return p;
}

static void add(struct list *l, const char *s)
{
    if (l->n + 1 >= l->cap) {
        l->cap = l->cap ? l->cap * 2 : 32;
        l->v = grow(l->v, (size_t)l->cap * sizeof *l->v);
    }
    l->v[l->n] = grow(NULL, strlen(s) + 1);
    strcpy(l->v[l->n++], s);
    l->v[l->n] = NULL;
}

static void add_list(struct list *l, const struct list *m)
{
    int i;

    for (i = 0; i < m->n; i++)
        add(l, m->v[i]);
}

static char *join(const char *a, const char *b)
{
    char *p = grow(NULL, strlen(a) + strlen(b) + 1);

    strcpy(p, a);
    strcat(p, b);
    return p;
}

static int exists(const char *path)
{
    return access(path, F_OK) == 0;
}

static int run(struct list *cmd)
{
    pid_t pid;
    int status = 0, i;

    if (verbose) {
        for (i = 0; i < cmd->n; i++)
            fprintf(stderr, "%s%s", cmd->v[i], i + 1 < cmd->n ? " " : "\n");
    }
    fflush(stdout);
    pid = fork();
    if (pid < 0)
        die("cannot start", cmd->v[0]);
    if (pid == 0) {
        execvp(cmd->v[0], cmd->v);
        fprintf(stderr, "ncc: error: cannot run %s\n", cmd->v[0]);
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0)
        ;
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    fprintf(stderr, "ncc: error: %s was killed by signal %d\n", cmd->v[0], WTERMSIG(status));
    return 1;
}

/* ---- tool selection --------------------------------------------------- */

static const char *const tool_name[NSTAGES] = {"ncpp", "ncc1", "nas", "nld"};
static const char *const tool_env[NSTAGES] = {"NCC_CPP", "NCC_CC1", "NCC_AS", "NCC_LD"};

/* Path of our own tool or of a named replacement; NULL: the GNU crutch. */
static char *tool(int st)
{
    const char *e = getenv(tool_env[st]);
    char *own = join(bindir, tool_name[st]);

    if (!e && st != ST_CC1)
        e = getenv("NCC_TOOLCHAIN");
    if (e && strcmp(e, "gnu") == 0)
        return NULL;
    if (e && *e && strcmp(e, "n2d") != 0)
        return join(e, "");
    if (e || st == ST_CC1 || exists(own))
        return own;
    return NULL;
}

static void add_dk(struct list *l, const char *prog)
{
    const char *dk = getenv("NCC_DK");

    if (!dk || strcmp(dk, "none") != 0)         /* "none": already inside the container */
        add(l, dk ? dk : join(bindir, "../../../tools/dk"));
    add(l, prog);
}

/* ---- main ------------------------------------------------------------- */

static int ends_with(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);

    return a > b && strcmp(s + a - b, suffix) == 0;
}

static char *replace_suffix(const char *path, const char *suffix)
{
    const char *base = strrchr(path, '/'), *dot;
    char *p;
    size_t n;

    base = base ? base + 1 : path;      /* output goes to the current directory */
    dot = strrchr(base, '.');
    n = dot ? (size_t)(dot - base) : strlen(base);
    p = grow(NULL, n + strlen(suffix) + 1);
    memcpy(p, base, n);
    strcpy(p + n, suffix);
    return p;
}

/* Temporaries live next to the output: the container only sees the repository. */
static char *temp_file(const char *out, const char *suffix)
{
    static int count;
    char num[48], *p;

    snprintf(num, sizeof num, ".ncc%ld-%d", (long)getpid(), count++);
    p = join(join(out, num), suffix);
    add(&temps, p);
    return p;
}

static void clean_up(void)
{
    while (temps.n > 0)
        remove(temps.v[--temps.n]);
}

int main(int argc, char **argv)
{
    struct list inputs, cppargs, ldargs, libs, cmd;
    const char *out = NULL, *opt = "-O0", *slash = strrchr(argv[0], '/');
    const char *sysroot = getenv("NCC_SYSROOT");
    int mode = 'l', syntax_only = 0, nostdlib = 0, nostdinc = 0, nowarn = 0, i, k, rc = 0, have_text = 0, nsrc = 0;
    char *inc, *lib;

    memset(&inputs, 0, sizeof inputs);
    memset(&cppargs, 0, sizeof cppargs);
    memset(&ldargs, 0, sizeof ldargs);
    memset(&libs, 0, sizeof libs);
    if (slash) {
        bindir = join(argv[0], "");
        bindir[slash - argv[0] + 1] = 0;
    } else {
        bindir = join("/bin/", "");
    }
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) {
            add(&inputs, a);
        } else if (strcmp(a, "-c") == 0 || strcmp(a, "-S") == 0 || strcmp(a, "-E") == 0) {
            mode = a[1];
        } else if (a[1] == 'o') {
            if (!a[2] && i + 1 >= argc)
                die("missing argument to", a);
            out = a[2] ? a + 2 : argv[++i];
        } else if (a[1] == 'I' || a[1] == 'D' || a[1] == 'U') {
            add(&cppargs, a);
            if (!a[2]) {
                if (i + 1 >= argc)
                    die("missing argument to", a);
                add(&cppargs, argv[++i]);
            }
        } else if (strcmp(a, "-include") == 0 || strcmp(a, "-isystem") == 0) {
            if (i + 1 >= argc)
                die("missing argument to", a);
            add(&cppargs, a);
            add(&cppargs, argv[++i]);
        } else if (a[1] == 'O') {
            opt = strcmp(a, "-O0") == 0 ? "-O0" : strcmp(a, "-O") == 0 || strcmp(a, "-O1") == 0 ? "-O1"
                                                                                               : "-O2";
        } else if (a[1] == 'l' || a[1] == 'L') {
            add(a[1] == 'l' ? &inputs : &ldargs, a);
        } else if (strncmp(a, "-Wl,", 4) == 0) {
            char *s = join(a + 4, ""), *c;
            while (s) {
                c = strchr(s, ',');
                if (c)
                    *c++ = 0;
                if (strncmp(s, "-Ttext", 6) == 0)
                    have_text = 1;
                add(&ldargs, s);
                s = c;
            }
        } else if (strcmp(a, "-nostdlib") == 0) {
            nostdlib = 1;
        } else if (strcmp(a, "-nostdinc") == 0) {
            nostdinc = 1;
        } else if (strcmp(a, "-fsyntax-only") == 0) {
            syntax_only = 1;
        } else if (strcmp(a, "-static") == 0) {
            /* the only kind there is */
        } else if (strcmp(a, "-w") == 0) {
            nowarn = 1;
        } else if (strcmp(a, "-v") == 0) {
            verbose = 1;
        } else if (a[1] == 'g' || a[1] == 'W' || a[1] == 'f' || a[1] == 'm' || a[1] == 'p'
                   || strncmp(a, "-std=", 5) == 0 || strcmp(a, "-ansi") == 0) {
            /* accepted for compatibility, no effect */
        } else {
            die("unknown option", a);
        }
    }
    for (i = 0; i < inputs.n; i++)
        nsrc += inputs.v[i][0] != '-';
    if (nsrc == 0)
        die("no input files", NULL);
    if (syntax_only) {          /* compile, and drop the result */
        mode = 'S';
        out = NULL;
    }
    if (out && mode != 'l' && nsrc > 1)
        die("-o with several files needs linking", NULL);
    if (!sysroot)
        sysroot = strcmp(bindir, "/bin/") == 0 ? "/usr" : join(bindir, "../../target-n2d");
    inc = join(sysroot, "/include");
    lib = join(sysroot, "/lib");

    for (i = 0; i < inputs.n && rc == 0; i++) {
        const char *in = inputs.v[i], *cur = in, *final;
        int is_c = ends_with(in, ".c"), is_S = ends_with(in, ".S"), is_i = ends_with(in, ".i");
        int is_s = ends_with(in, ".s");
        const char *anchor = out ? out : mode == 'l' ? "a.out" : replace_suffix(in, "");
        char *t;

        if (in[0] == '-' && in[1] == 'l') {
            add(&libs, in);
            continue;
        }
        if (!is_c && !is_S && !is_i && !is_s) { /* object or archive */
            if (mode == 'l')
                add(&libs, in);
            continue;
        }
        if (is_c || is_S) {
            char *own = tool(ST_CPP);
            memset(&cmd, 0, sizeof cmd);
            if (own) {
                add(&cmd, own);
            } else {
                add(&cmd, "gcc");
                add(&cmd, "-E");
                add(&cmd, "-undef");
                add(&cmd, "-nostdinc");
                add(&cmd, "-std=c99");
                add(&cmd, "-w");
            }
            for (k = 0; k < (int)(sizeof predefined / sizeof predefined[0]); k++)
                add(&cmd, predefined[k]);
            if (is_S)
                add(&cmd, "-D__ASSEMBLER__=1");
            else if (strcmp(opt, "-O0") != 0)
                add(&cmd, "-D__OPTIMIZE__=1");
            add_list(&cmd, &cppargs);
            if (!nostdinc) {
                add(&cmd, "-isystem");
                add(&cmd, inc);
            }
            if (is_S && !own) {
                add(&cmd, "-x");
                add(&cmd, "assembler-with-cpp");
            }
            add(&cmd, in);
            if (mode != 'E' || out) {
                add(&cmd, "-o");
                t = mode == 'E' ? join(out, "") : temp_file(anchor, is_S ? ".s" : ".i");
                add(&cmd, t);
                cur = t;
            }
            rc = run(&cmd);
            if (rc || mode == 'E')
                continue;
        } else if (mode == 'E') {
            continue;
        }
        if (is_c || is_i) {
            char *own = tool(ST_CC1);
            final = mode == 'S' && !syntax_only ? (out ? out : replace_suffix(in, ".s")) : temp_file(anchor, ".s");
            memset(&cmd, 0, sizeof cmd);
            if (own) {
                add(&cmd, own);
                if (nowarn)
                    add(&cmd, "-w");
            } else {
                add_dk(&cmd, "riscv64-unknown-elf-gcc");
                add(&cmd, "-march=rv32ima_zicsr_zifencei");
                add(&cmd, "-mabi=ilp32");
                add(&cmd, "-funsigned-char");
                add(&cmd, "-ffreestanding");
                add(&cmd, "-S");
            }
            add(&cmd, opt);
            add(&cmd, "-o");
            add(&cmd, final);
            add(&cmd, cur);
            rc = run(&cmd);
            cur = final;
        }
        if (rc || mode == 'S')
            continue;
        {
            char *own = tool(ST_AS);
            final = mode == 'c' ? (out ? out : replace_suffix(in, ".o")) : temp_file(anchor, ".o");
            memset(&cmd, 0, sizeof cmd);
            if (own) {
                add(&cmd, own);
            } else {
                add_dk(&cmd, "riscv64-unknown-elf-as");
                add(&cmd, "-march=rv32ima_zicsr_zifencei");
                add(&cmd, "-mabi=ilp32");
                add(&cmd, "-mno-relax");
            }
            add(&cmd, "-o");
            add(&cmd, final);
            add(&cmd, cur);
            rc = run(&cmd);
            if (mode == 'l')
                add(&libs, final);
        }
    }
    if (rc == 0 && mode == 'l') {
        char *own = tool(ST_LD);
        memset(&cmd, 0, sizeof cmd);
        if (own) {
            add(&cmd, own);
        } else {
            add_dk(&cmd, "riscv64-unknown-elf-ld");
            add(&cmd, "-melf32lriscv");
            add(&cmd, "--no-relax");
        }
        add(&cmd, "-static");
        add(&cmd, "-o");
        add(&cmd, out ? out : "a.out");
        /* The linker writes with plain stdio, which keeps the mode of an existing file. */
        remove(out ? out : "a.out");
        i = open(out ? out : "a.out", O_WRONLY | O_CREAT | O_TRUNC, 0777);
        if (i >= 0)
            close(i);
        if (!have_text)
            add(&cmd, "-Ttext=0x10000");
        add_list(&cmd, &ldargs);
        if (!nostdlib)
            add(&cmd, join(lib, "/crt0.o"));
        add_list(&cmd, &libs);
        if (!nostdlib) {
            add(&cmd, join("-L", lib));
            add(&cmd, "-lc");
            add(&cmd, "-lrt");
        }
        rc = run(&cmd);
        if (rc)
            remove(out ? out : "a.out");
    }
    clean_up();
    return rc != 0;
}
