/* ncc1 [-O0|-O1|-O2] [-w] [-dump-ir[=2]] [-verify-ir] [-regs=N] [-o out.s] in.i */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ncc1.h"

int main(int argc, char **argv)
{
    const char *in = NULL, *outname = NULL;
    struct buf b;
    struct symbol *s;
    FILE *f;
    int i;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-o") == 0 && i + 1 < argc)
            outname = argv[++i];
        else if (strcmp(a, "-O0") == 0)
            opt_level = 0;
        else if (strcmp(a, "-O") == 0 || strcmp(a, "-O1") == 0)
            opt_level = 1;
        else if (strcmp(a, "-O2") == 0)
            opt_level = 2;
        else if (strcmp(a, "-w") == 0)
            opt_warn = 0;
        else if (strcmp(a, "-dump-ir") == 0)
            opt_dump = 1;
        else if (strcmp(a, "-dump-ir=2") == 0)
            opt_dump = 2;
        else if (strcmp(a, "-verify-ir") == 0)
            opt_verify = 1;
        else if (strncmp(a, "-regs=", 6) == 0)
            opt_regs = atoi(a + 6);
        else if (a[0] == '-' && a[1])
            fatal("unknown option %s", a);
        else if (in)
            fatal("more than one input file");
        else
            in = a;
    }
    if (!in)
        fatal("usage: ncc1 [-O0|-O1|-O2] [-w] [-o out.s] in.i");
    types_init();
    lex_open(in);
    parse_unit();
    if (nerrors)
        return 1;
    optimize_unit(statics);
    b.p = NULL;
    b.len = b.cap = 0;
    if (opt_dump == 1) {
        for (s = statics; s; s = s->all_next)
            if (s->fn)
                ir_dump(s->fn, &b);
    } else {
        emit_unit(&b);
    }
    if (nerrors)
        return 1;
    f = outname && strcmp(outname, "-") != 0 ? fopen(outname, "wb") : stdout;
    if (!f)
        fatal("cannot write %s", outname);
    if (b.len && fwrite(b.p, 1, b.len, f) != b.len)
        fatal("write error");
    if (f != stdout ? fclose(f) != 0 : fflush(f) != 0)
        fatal("write error");
    return 0;
}
