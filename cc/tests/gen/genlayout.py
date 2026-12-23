#!/usr/bin/env python3
"""genlayout.py SEED [SIZE]: records with every kind of member, bit-fields of every type
and width, packed and aligned attributes and #pragma pack: size, alignment, offsets, the
bytes each member occupies, what static initialisers write, values through copies and
calls. The layout is that of GCC (the reference); the types used have the same size and
alignment on the host, so the host's transcript is the expected one too."""
import random
import sys

SEED = int(sys.argv[1]) if len(sys.argv) > 1 else 1
SIZE = int(sys.argv[2]) if len(sys.argv) > 2 else 3
R = random.Random(SEED * 7919 + 3)

SCALAR = [("signed char", 8), ("unsigned char", 8), ("short", 16), ("unsigned short", 16), ("int", 32), ("unsigned", 32),
          ("long long", 64), ("unsigned long long", 64), ("float", 0), ("double", 0), ("_Bool", 1)]
BFTYPE = [("signed char", 8), ("unsigned char", 8), ("short", 16), ("unsigned short", 16), ("int", 32), ("unsigned", 32),
          ("long long", 64), ("unsigned long long", 64), ("_Bool", 1)]

print(f"/* genlayout.py {SEED} {SIZE} */")
print("""#include <stddef.h>
#include <stdio.h>
#include <string.h>
volatile int vz;
static void dump(const char *what, const void *p, unsigned n)
{
    const unsigned char *q = p; unsigned k;
    printf("%s:", what);
    for (k = 0; k < n; k++) printf(" %02x", q[k]);
    printf("\\n");
}""")

types = []          # (name, keyword, members): members = (name, kind, type, bits) kind: s scalar, b bit-field, r record, a array


def member(k, depth, union, tight):
    r = R.random()
    attr = ""
    if R.random() < 0.12:
        attr = " __attribute__((packed))"
        tight = True
    elif R.random() < 0.10:
        attr = f" __attribute__((aligned({R.choice([1, 2, 4, 8, 16])})))"
    if r < 0.40:
        t, bits = R.choice(BFTYPE)
        if R.random() < 0.12:                           # a gap without a name, maybe of width 0
            w = R.choice([0, 0, R.randrange(1, bits + 1)]) if bits > 1 else R.choice([0, 1])
            return None, f"{t} : {min(w, 57) if tight else w};"
        w = R.choice([1, 1, 2, 3, 7, 8, 9, 15, 16, 17, 24, 31, 32, 33, 40, 63, 64, R.randrange(1, 65)])
        w = min(w, bits)
        if tight:                                       # ncc1 refuses a packed bit-field that touches nine bytes
            w = min(w, 57)
        if "aligned" in attr and R.random() < 0.7:
            attr = ""
        return (f"m{k}", "b", t, w), f"{t} m{k} : {w}{attr};"
    if r < 0.75 or not types or depth > 1:
        t, bits = R.choice(SCALAR)
        if R.random() < 0.15:
            n = R.randrange(1, 4)
            return (f"m{k}", "a", t, n), f"{t} m{k}[{n}]{attr};"
        return (f"m{k}", "s", t, bits), f"{t} m{k}{attr};"
    name, kw, _ = R.choice(types)
    return (f"m{k}", "r", f"{kw} {name}", 0), f"{kw} {name} m{k}{attr};"


for n in range(3 + SIZE * 2):
    kw = "union" if R.random() < 0.15 else "struct"
    pack = R.choice([0, 0, 0, 1, 2, 4, 8])
    tattr = R.choice(["", "", "", " __attribute__((packed))", f" __attribute__((aligned({R.choice([2, 4, 8, 16])})))",
                      " __attribute__((packed, aligned(2)))"])
    members, lines = [], []
    for k in range(R.randrange(1, 4 + SIZE)):
        m, text = member(k, 0, kw == "union", bool(pack) or "packed" in tattr)
        lines.append("    " + text)
        if m:
            members.append(m)
    if not members:
        members.append(("mz", "s", "int", 32))
        lines.append("    int mz;")
    if pack:
        print(f"#pragma pack(push, {pack})")
    print(f"{kw} T{n} {{\n" + "\n".join(lines) + f"\n}}{tattr};")
    if pack:
        print("#pragma pack(pop)")
    types.append((f"T{n}", kw, members))


def is_float(t):
    return t in ("float", "double")


def value(t, bits, i):
    """A constant that member type t of 'bits' bits holds exactly."""
    if is_float(t):
        return f"{R.randrange(-2000, 2000)}.{R.choice(['0', '5', '25', '125'])}"
    if t == "_Bool":
        return str(R.randrange(2))
    v = R.getrandbits(bits)
    if t.startswith("unsigned") or bits == 0:
        return f"{v}u" if bits <= 32 else f"{v}ull"
    if v >> (bits - 1):
        v -= 1 << bits
    if bits == 64 and v == -(1 << 63):
        v += 1
    return f"({v})" if bits <= 32 else f"({v}ll)"


def fmt(t, e):
    if is_float(t):
        return "%.3f", f"(double){e}"
    if "long long" in t:
        return ("%llu", f"(unsigned long long){e}") if t.startswith("unsigned") else ("%lld", f"(long long){e}")
    return ("%u", f"(unsigned){e}") if t.startswith("unsigned") or t == "_Bool" else ("%d", f"(int){e}")


def leaves(prefix, members, depth=0):
    """Scalar lvalues below prefix: (expression, type, bits, is bit-field)."""
    out = []
    for name, kind, t, bits in members:
        if kind == "r":
            sub = next(x for x in types if f"{x[1]} {x[0]}" == t)
            if depth < 2:                               # of a union only one member holds a value
                out += leaves(f"{prefix}.{name}", sub[2][:1] if sub[1] == "union" else sub[2], depth + 1)
        elif kind == "a":
            b = dict(SCALAR)[t]
            for j in range(bits):
                out.append((f"{prefix}.{name}[{j}]", t, b, False))
        else:
            out.append((f"{prefix}.{name}", t, bits, kind == "b"))
    return out


# static objects with initialisers: only the first member of a union can be initialised in C99 without designators,
# so every object is initialised by designators of its top-level scalar and bit-field members
for n, (name, kw, members) in enumerate(types):
    inits = []
    for mname, kind, t, bits in (members[:1] if kw == "union" else members):
        if kind in "sb":
            inits.append(f".{mname} = {value(t, bits, n)}")
        elif kind == "a":
            inits.append(f".{mname} = {{{', '.join(value(t, dict(SCALAR)[t], n) for _ in range(bits))}}}")
    print(f"static {kw} {name} g{n} = {{{', '.join(inits) if inits else '0'}}};")
    print(f"static {kw} {name} ga{n}[3];")
    print(f"static {kw} {name} id{n}({kw} {name} v, int k) {{ if (k + vz > 0) return id{n}(v, k - 1); return v; }}")
    print(f"struct W{n} {{ char c; {kw} {name} t; }};")

print("int main(void)\n{")
for n, (name, kw, members) in enumerate(types):
    print(f"    {kw} {name} v{n}, w{n};")
for n, (name, kw, members) in enumerate(types):
    T = f"{kw} {name}"
    print(f'    printf("T{n}: size %u align %u in-struct %u stride %u\\n", (unsigned)sizeof({T}), (unsigned)__alignof__({T}), '
          f"(unsigned)offsetof(struct W{n}, t), (unsigned)((char *)&ga{n}[1] - (char *)&ga{n}[0]));")
    offs = [m for m in members if m[1] != "b"]
    if offs:
        print(f'    printf(" offsets' + " %u" * len(offs) + '\\n", ' + ", ".join(f"(unsigned)offsetof({T}, {m[0]})" for m in offs) + ");")
    print(f'    dump(" static", &g{n}, sizeof g{n});')
    ls = leaves(f"v{n}", members)
    # which bytes each member occupies: all ones into zeroes, then zero into all ones
    for e, t, bits, bf in ls:
        ones = "1" if t == "_Bool" else "-1" if not is_float(t) else "-1.0"
        print(f"    memset(&v{n}, 0, sizeof v{n}); {e} = ({t}){ones}; dump(\" {e} ones\", &v{n}, sizeof v{n});")
        if not is_float(t):
            print(f"    memset(&v{n}, 0xff, sizeof v{n}); {e} = 0; dump(\" {e} zero\", &v{n}, sizeof v{n});")
    # values: written, read back (sign and truncation), copied, passed and returned
    print(f"    memset(&v{n}, 0, sizeof v{n});")
    if kw == "union":
        ls = ls[:1] if ls else []
    for e, t, bits, bf in ls:
        print(f"    {e} = ({t}){value(t, bits if not is_float(t) else 0, n)};")
    for e, t, bits, bf in ls:
        if not is_float(t) and t != "_Bool" and R.random() < 0.5:
            print(f"    {e} = ({t})((unsigned long long){e} * 3u + {R.randrange(1, 99)}u + (unsigned)vz);")
    print(f"    w{n} = id{n}(v{n}, 2); ga{n}[1] = w{n}; ga{n}[2] = ga{n}[1];")
    if ls:
        f = [fmt(t, e.replace(f"v{n}", f"ga{n}[2]", 1)) for e, t, bits, bf in ls]
        print(f'    printf(" values ' + " ".join(x[0] for x in f) + '\\n", ' + ", ".join(x[1] for x in f) + ");")
    print(f'    dump(" bytes", &v{n}, sizeof v{n});')
print("    return 0;\n}")
