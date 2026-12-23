#!/usr/bin/env python3
"""Generates ABI interoperability tests: a caller and a callee in separate files that
exchange random argument lists, structs, results and variadic calls.
(long double is left out: it is 64 bits for us and 128 for the psABI.)
usage: abi_gen.py SEED OUTDIR  ->  OUTDIR/{call,def}.c and types.h"""
import random
import sys

rnd = random.Random(int(sys.argv[1]))
out = sys.argv[2]
SCALARS = [("signed char", -100, 100), ("char", 0, 255), ("short", -30000, 30000),
           ("unsigned short", 0, 65535), ("int", -2**31 + 1, 2**31 - 1), ("unsigned", 0, 2**32 - 1),
           ("long long", -2**62, 2**62), ("unsigned long long", 0, 2**64 - 1), ("float", 0, 0),
           ("double", 0, 0), ("_Bool", 0, 1), ("char *", 0, 0)]
VARIADIC = ["int", "unsigned", "long long", "unsigned long long", "double", "char *"]
structs = []


def scalar(names=None):
    return rnd.choice([s for s in SCALARS if not names or s[0] in names])


def value(t):
    n, lo, hi = t
    if n in ("float", "double"):
        return f"{rnd.randrange(-4000, 4000)}.{rnd.choice(['0', '25', '5', '75'])}" + ("f" if n == "float" else "")
    if n == "char *":
        return f'(char *){rnd.randrange(1 << 30)}'
    v = rnd.randrange(lo, hi + 1)
    return f"{v}" + ("ull" if n[0] == "u" and v > 2**31 - 1 else "ll" if abs(v) > 2**31 - 1 else "")


def make_struct(i):
    kind = "union" if rnd.random() < 0.15 else "struct"
    fields = []
    for k in range(rnd.choice([1, 1, 2, 2, 3, 4, 6])):
        r = rnd.random()
        if r < 0.2 and structs:
            fields.append(("s", rnd.choice(structs)["name"], f"m{k}", ""))
        elif r < 0.35:
            t = scalar(["signed char", "char", "short", "int", "float"])
            fields.append(("a", t, f"m{k}", f"[{rnd.randrange(1, 5)}]"))
        elif r < 0.55:
            t = scalar(["signed char", "char", "short", "unsigned short", "int", "unsigned", "long long",
                        "unsigned long long", "_Bool"])
            w = {"signed char": 8, "char": 8, "short": 16, "unsigned short": 16, "int": 32, "unsigned": 32,
                 "_Bool": 1}.get(t[0], 64)
            fields.append(("b", t, f"m{k}", f" : {rnd.randrange(1, w + 1)}"))
        else:
            fields.append(("f", scalar(), f"m{k}", ""))
    s = {"name": f"{kind} S{i}", "fields": fields}
    return s


for i in range(12):
    structs.append(make_struct(i))
h = ["#include <stdarg.h>", "#include <stddef.h>", "int printf(const char *, ...);",
     "void *memset(void *, int, size_t);",
     "void show(const char *what, const void *p, unsigned n);"]
for s in structs:
    body = " ".join(f"{f[1] if f[0] == 's' else f[1][0]} {f[2]}{f[3]};" for f in s["fields"])
    h.append(f"{s['name']} {{ {body} }};")
    tag = s["name"].split()[1]
    h.append(f"extern {s['name']} g{tag}[2];")


def set_struct(s, var, call):
    call.append(f"memset(&{var}, 0, sizeof {var});")
    fs = s["fields"][:1] if s["name"].startswith("union") else s["fields"]
    for f in fs:
        if f[0] == "s":
            sub = next(x for x in structs if x["name"] == f[1])
            set_struct2(sub, f"{var}.{f[2]}", call)
        elif f[0] == "a":
            for k in range(int(f[3][1:-1])):
                call.append(f"{var}.{f[2]}[{k}] = {value(f[1])};")
        else:
            call.append(f"{var}.{f[2]} = {value(f[1])};")


def set_struct2(s, var, call):
    fs = s["fields"][:1] if s["name"].startswith("union") else s["fields"]
    for f in fs:
        if f[0] == "s":
            set_struct2(next(x for x in structs if x["name"] == f[1]), f"{var}.{f[2]}", call)
        elif f[0] == "a":
            call.append(f"{var}.{f[2]}[0] = {value(f[1])};")
        else:
            call.append(f"{var}.{f[2]} = {value(f[1])};")


call = ['#include "types.h"', "int main(void)", "{"]
defs = ['#include "types.h"']
decl = []
# layout: sizes, alignments and the bytes written through every member, from both sides
for s in structs:
    tag = s["name"].split()[1]
    decl.append(f"void layout{tag}(void);")
    body = []
    set_struct(s, f"g{tag}[1]", body)
    defs += [f"{s['name']} g{tag}[2];", f"void layout{tag}(void)", "{",
             f'    printf("{tag} %u\\n", (unsigned)sizeof({s["name"]}));'] + ["    " + b for b in body]
    offs = " ".join(f'printf(" %u", (unsigned)offsetof({s["name"]}, {f[2]}));' for f in s["fields"] if f[0] != "b")
    defs += ["    " + offs, f'    show("{tag}", &g{tag}[1], sizeof g{tag}[1]);', "}"]
    call.append(f"    {{ {s['name']} v; layout{tag}();")
    body = []
    call.append(f"      v = g{tag}[1];")
    call.append(f'      printf("{tag} %u %d\\n", (unsigned)sizeof v, (int)((char *)&g{tag}[1] - (char *)g{tag}));')
    for f in s["fields"]:
        if f[0] == "b":
            call.append(f'      printf(" %lld", (long long)v.{f[2]});')
        elif f[0] == "f":
            call.append(f'      printf(" %lld", (long long){"(long)" if f[1][0] == "char *" else ""}v.{f[2]});')
    call.append("    }")
for n in range(40):
    variadic = rnd.random() < 0.35
    args = []
    for k in range(rnd.randrange(0, 13)):
        args.append(("S", rnd.choice(structs)) if rnd.random() < 0.3 else ("V", scalar()))
    if variadic and not args:
        args = [("V", scalar())]
    nfixed = rnd.randrange(1, len(args) + 1) if variadic else len(args)
    if variadic:
        args = args[:nfixed] + [a if a[0] == "S" else ("V", scalar(VARIADIC)) for a in args[nfixed:]]
        if args[nfixed - 1][0] == "V" and args[nfixed - 1][1][0] in ("char", "signed char", "short", "float", "_Bool", "unsigned short"):
            args[nfixed - 1] = ("V", scalar(["int", "long long", "double"]))
    ret = ("S", rnd.choice(structs)) if rnd.random() < 0.4 else ("V", scalar())
    tn = lambda a: a[1]["name"] if a[0] == "S" else a[1][0]
    params = ", ".join(f"{tn(a)} a{k}" for k, a in enumerate(args[:nfixed])) + (", ..." if variadic else "")
    sig = f"{tn(ret)} f{n}({params or 'void'})"
    decl.append(sig + ";")
    defs += [sig, "{", f"    {tn(ret)} r;"]
    body = []
    if variadic:
        defs.append("    va_list ap;")
        for k in range(nfixed, len(args)):
            defs.append(f"    {tn(args[k])} a{k};")
        body.append(f"va_start(ap, a{nfixed - 1});")
        body += [f"a{k} = va_arg(ap, {tn(args[k])});" for k in range(nfixed, len(args))]
        body.append("va_end(ap);")
    body.append(f'printf("f{n}");')
    for k, a in enumerate(args):
        # structs have padding: they were cleared before being filled in, but copies need not
        # keep padding, so print members
        if a[0] == "V":
            body.append(f'show("a{k}", &a{k}, sizeof a{k});')
        else:
            for f in a[1]["fields"]:
                if f[0] == "b":
                    body.append(f'printf(" %lld", (long long)a{k}.{f[2]});')
                elif f[0] != "s":
                    body.append(f'show("a{k}", &a{k}.{f[2]}, sizeof a{k}.{f[2]});')
                    if a[1]["name"].startswith("union"):
                        break
    if ret[0] == "S":
        set_struct(ret[1], "r", body)
    else:
        body.append(f"r = {value(ret[1])};")
    defs += ["    " + b for b in body] + ["    return r;", "}"]
    call.append("    {")
    pre, act = [], []
    for k, a in enumerate(args):
        if a[0] == "S":
            call.append(f"      {tn(a)} v{k};")
            set_struct(a[1], f"v{k}", pre)
            act.append(f"v{k}")
        elif k >= nfixed:
            act.append(f"({a[1][0]}){value(a[1])}")
        else:
            act.append(value(a[1]))
    call.append(f"      {tn(ret)} r;")
    call += ["      " + p for p in pre]
    call.append(f"      r = f{n}({', '.join(act)});")
    if ret[0] == "V":
        call.append('      show("ret", &r, sizeof r);')
    else:
        for f in ret[1]["fields"]:
            if f[0] == "b":
                call.append(f'      printf(" %lld", (long long)r.{f[2]});')
            elif f[0] != "s":
                call.append(f'      show("ret", &r.{f[2]}, sizeof r.{f[2]});')
            if ret[1]["name"].startswith("union"):
                break
    call.append('      printf("\\n");')
    call.append("    }")
call += ["    return 0;", "}"]
defs.append("""void show(const char *what, const void *p, unsigned n)
{
    const unsigned char *b = p;
    printf(" %s:", what);
    while (n--)
        printf("%02x", *b++);
}""")
open(out + "/types.h", "w").write("\n".join(h + decl) + "\n")
open(out + "/call.c", "w").write("\n".join(call) + "\n")
open(out + "/def.c", "w").write("\n".join(defs) + "\n")
