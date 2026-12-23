#!/usr/bin/env python3
"""Random constant expressions, each evaluated four ways that must agree bit for bit:
as a static initialiser (folded by the front end), as a local initialiser, with every
leaf read from a 'static const' object (folded by the optimiser, computed at run time at
-O0) and with every leaf read from a volatile object (computed at run time by the
generated code, the 64-bit helpers and the soft-float library). Integer expressions are
also used as an enumeration constant, an array size and a case label.
usage: genconst.py SEED [SIZE] > prog.c

The program checks itself (exit status 1 and a line 'BAD' on a disagreement) and prints
all values, so the transcript can also be compared across options and with the host.

No undefined behaviour: + - * wrap in unsigned types or cannot overflow, divisions and
shifts are guarded or masked, a floating value is converted to an integer only behind a
range test (the operand not chosen may hold what would be undefined: it is not
evaluated). NaNs are printed as one value: sign and payload are not compared."""
import random
import sys

seed = int(sys.argv[1])
SIZE = int(sys.argv[2]) if len(sys.argv) > 2 else 3
R = random.Random(seed * 104729 + 7)

INTS = ["s8", "u8", "s16", "u16", "s32", "u32", "s64", "u64"]
BITS = {"s8": 8, "u8": 8, "s16": 16, "u16": 16, "s32": 32, "u32": 32, "s64": 64, "u64": 64}
EDGES = [0, 0, 1, 1, 2, 3, 7, 8, 15, 16, 31, 32, 33, 63, 64, 127, 128, 255, 256, 32767, 32768, 65535, 65536,
         0x7fffffff, 0x80000000, 0xffffffff, 0x100000000, 0x7fffffffffffffff, 0x8000000000000000,
         0xffffffffffffffff, 0xfffffffffffffffe, 0xffffffff00000000, 0x00000000ffffffff, 0x8000000080000000,
         0x1fffffffffffff, 0x20000000000001, 0x1000001, 0xffffff, 0x123456789abcdef0, 0xdeadbeef, 10, 100, 1000000007]
FLOATS = ["0.0", "-0.0", "1.0", "-1.0", "0.5", "1.5", "2.5", "-2.5", "0.1", "0.1f", "1.0f", "3.0f", "16777216.0f", "16777217.0",
          "1e10", "-1e10", "1e19", "1.8446744073709552e19", "9.2233720368547758e18", "-9.2233720368547758e18",
          "2147483647.0", "2147483648.0", "-2147483648.0", "-2147483649.0", "4294967295.0", "4294967296.0", "4294967295.5",
          "0.99999999999999989", "-0.99999999999999989", "1e308", "1.7976931348623157e308", "4.9406564584124654e-324",
          "2.2250738585072014e-308", "3.4028234663852886e38f", "3.4028235e38", "1.4012984643248171e-45f", "1e-320",
          "1e39", "1e-46", "9007199254740993.0", "0x1p-1074", "0x1.fffffep127f", "0x1p63", "0x1.8p1", "1.0000001f",
          "123456.789", "0.33333333333333331", "6.0221407599999999e23", "1e22", "5e-324", "33554433.0f", "8388609.5"]
nleaf = 0
leaves = []         # (number, type, literal)


def leaf_int():
    global nleaf
    t = R.choice(INTS)
    v = R.choice(EDGES) if R.random() < 0.7 else R.getrandbits(R.choice([4, 8, 16, 32, 64]))
    if R.random() < 0.3:
        v = -v
    v &= (1 << BITS[t]) - 1
    lit = f"({t}){v:#x}u{'ll' if BITS[t] == 64 else ''}"
    nleaf += 1
    leaves.append((nleaf, t, lit))
    return f"@{nleaf}@"


def leaf_fp():
    global nleaf
    lit = R.choice(FLOATS)
    if R.random() < 0.15:
        lit = repr(R.uniform(-1, 1) * 10.0 ** R.randrange(-30, 30))
    t = "float" if lit.endswith("f") else R.choice(["double", "double", "float"])
    nleaf += 1
    leaves.append((nleaf, t, f"({t}){lit}"))
    return f"@{nleaf}@"


def to_int(e, t):
    """A floating expression e as integer type t, behind a range test."""
    lo, hi, via = {32: ("-2147483649.0", "2147483648.0", "s32"), 64: ("-9223372036854775808.0", "9223372036854775808.0", "s64")}[32 if BITS[t] <= 32 else 64]
    if t == "u32":
        lo, hi, via = "-1.0", "4294967296.0", "u32"
    elif t == "u64":
        lo, hi, via = "-1.0", "18446744073709551616.0", "u64"
    cmp = ">=" if via == "s64" else ">"
    return f"((({e}) {cmp} {lo} && ({e}) < {hi}) ? ({t})({via})({e}) : ({t}){R.randrange(100)})"


def ie(d):
    """An expression of some integer type; returns (text, pure): pure is 2 for an integer constant
    expression, 1 for one with a division by zero or an oversized shift in an operand that is
    not evaluated (GCC refuses these as case labels, and only there), 0 otherwise."""
    r = R.random()
    if d <= 0 or r < 0.12:
        return leaf_int(), 2
    U = R.choice(["u32", "u64"])
    S = "s32" if U == "u32" else "s64"
    w = BITS[U]
    if r < 0.27:
        (a, pa), (b, pb) = ie(d - 1), ie(d - 1)
        op = R.choice("+-*")
        k = R.randrange(5)
        if k == 0:
            return f"(({U})({a}) {op} ({U})({b}))", min(pa, pb)
        if k == 1:
            return f"({S})(({U})({a}) {op} ({U})({b}))", min(pa, pb)
        if k == 2:      # cannot overflow: 32-bit values in 64 bits
            x, y = R.choice(["s32", "u32"]), R.choice(["s32", "u32"] if op != "*" else ["s32"])
            return f"((s64)({x})({a}) {op} (s64)({y})({b}))", min(pa, pb)
        if k == 3:      # the promotions of narrow types
            x, y = R.choice(["s8", "u8", "s16", "u16"]), R.choice(["s8", "u8"])
            return f"(({x})({a}) {op} ({y})({b}))", min(pa, pb)
        x, y = R.choice([("u32", "s32"), ("u64", "s32"), ("u64", "s64"), ("u32", "s16"), ("u64", "s8")])
        return f"(({x})({a}) {op} ({y})({b}))", min(pa, pb)             # mixed signedness, the common type is unsigned
    if r < 0.39:
        (a, pa), (b, pb) = ie(d - 1), ie(d - 1)
        op = R.choice("/%")
        k = R.randrange(4)
        if k == 0:
            return f"(({U})({a}) {op} (({U})({b}) | 1u))", min(pa, pb)
        if k == 1:
            return f"((({U})({b}) == 0) ? ({U})({a}) : ({U})({a}) {op} ({U})({b}))", min(pa, pb, 1)
        if k == 2:
            mn = "(-0x7fffffff - 1)" if S == "s32" else "(-0x7fffffffffffffffll - 1)"
            return f"((({S})({b}) == 0 || (({S})({a}) == {mn} && ({S})({b}) == -1)) ? ({S})({a}) : ({S})({a}) {op} ({S})({b}))", min(pa, pb, 1)
        x = R.choice(["s8", "s16", "u8", "u16"])                    # narrow signed by narrow: no overflow in int
        return f"((({x})({b}) == 0) ? 1 : ({R.choice(['s8', 's16', 'u16'])})({a}) {op} ({x})({b}))", min(pa, pb, 1)
    if r < 0.52:
        (a, pa), (b, pb) = ie(d - 1), ie(d - 1)
        k = R.randrange(6)
        if k == 0:
            return f"(({U})({a}) << (({b}) & {w - 1}))", min(pa, pb)
        if k == 1:
            return f"(({U})({a}) >> (({b}) & {w - 1}))", min(pa, pb)
        if k == 2:
            return f"(({S})({a}) >> (({b}) & {w - 1}))", min(pa, pb)
        if k == 3:      # the count may be too large in the operand that is not evaluated
            op = R.choice(["<<", ">>"])
            return f"(((({b}) & 127) >= {w}) ? ({U}){R.randrange(9)} : ({U})({a}) {op} (({b}) & 127))", min(pa, pb, 1)
        if k == 4:
            x = R.choice(["u8", "u16", "s8", "s16"])
            return f"(({x})({a}) >> (({b}) & 15))", min(pa, pb)
        return f"((u8)({a}) << (({b}) & 15))", min(pa, pb)
    if r < 0.62:
        (a, pa), (b, pb) = ie(d - 1), ie(d - 1)
        return f"(({a}) {R.choice('&|^')} ({b}))", min(pa, pb)
    if r < 0.68:
        a, pa = ie(d - 1)
        k = R.randrange(4)
        return [f"(~({a}))", f"(-({U})({a}))", f"(-(s64)(s32)({a}))", f"(!({a}))"][k], pa
    if r < 0.78:
        a, pa = ie(d - 1)
        return f"({R.choice(INTS)})({a})", pa
    if r < 0.86:
        (a, pa), (b, pb) = ie(d - 1), ie(d - 1)
        op = R.choice(["<", "<=", ">", ">=", "==", "!="])
        return f"(({a}) {op} ({b}))", min(pa, pb)
    if r < 0.90:
        (a, pa), (b, pb) = ie(d - 1), ie(d - 1)
        return f"(({a}) {R.choice(['&&', '||'])} ({b}))", min(pa, pb)
    if r < 0.95:
        (c, pc), (a, pa), (b, pb) = ie(d - 1), ie(d - 1), ie(d - 1)
        return f"(({c}) ? ({a}) : ({b}))", min(pa, pb, pc)
    k = R.randrange(3)
    if k == 0:
        return to_int(fe(d - 1), R.choice(INTS)), 0
    a, b = fe(d - 1), fe(d - 1) if R.random() < 0.8 else ie(d - 1)[0]
    if k == 1:
        return f"(({a}) {R.choice(['<', '<=', '>', '>=', '==', '!='])} ({b}))", 0
    return [f"(!({a}))", f"(({a}) && ({b}))", f"(({a}) || ({b}))"][R.randrange(3)], 0


def fe(d):
    """An expression of type float or double."""
    r = R.random()
    if d <= 0 or r < 0.15:
        return leaf_fp()
    if r < 0.60:
        a = fe(d - 1)
        b = fe(d - 1) if R.random() < 0.85 else ie(d - 1)[0]
        if R.random() < 0.5:
            a, b = b, a
        k = R.randrange(4)
        op = R.choice("+-*/")
        if k == 0:
            return f"(({a}) {op} ({b}))"
        if k == 1:
            return f"((float)({a}) {op} (float)({b}))"
        if k == 2:
            return f"((double)({a}) {op} (double)({b}))"
        return f"(float)(({a}) {op} ({b}))"
    if r < 0.80:
        return f"({R.choice(['float', 'double'])})({ie(d - 1)[0]})"
    if r < 0.88:
        return f"({R.choice(['float', 'double'])})({fe(d - 1)})"
    if r < 0.93:
        return f"(-({fe(d - 1)}))"
    return f"(({ie(d - 1)[0]}) ? ({fe(d - 1)}) : ({fe(d - 1)}))"


def subst(e, form):
    out = e
    for n, t, lit in leaves:
        out = out.replace(f"@{n}@", lit if form == "c" else f"{form}{n}")
    return out


print(r"""#include <stdio.h>
#include <string.h>
typedef signed char s8; typedef unsigned char u8; typedef short s16; typedef unsigned short u16;
typedef int s32; typedef unsigned u32; typedef long long s64; typedef unsigned long long u64;
static int bad;
static u64 bits_s8(s8 x) { return (u64)(s64)x; }
static u64 bits_u8(u8 x) { return x; }
static u64 bits_s16(s16 x) { return (u64)(s64)x; }
static u64 bits_u16(u16 x) { return x; }
static u64 bits_s32(s32 x) { return (u64)(s64)x; }
static u64 bits_u32(u32 x) { return x; }
static u64 bits_s64(s64 x) { return (u64)x; }
static u64 bits_u64(u64 x) { return x; }
static u64 bits_float(float x) { u32 u; if (x != x) return 0x7fc00000u; memcpy(&u, &x, 4); return u; }
static u64 bits_double(double x) { u64 u; if (x != x) return 0x7ff8000000000000ull; memcpy(&u, &x, 8); return u; }
static void chk(int n, u64 g, u64 l, u64 k, u64 v)
{
    printf("%d %08x%08x", n, (u32)(g >> 32), (u32)g);
    if (g != l || g != k || g != v) {
        bad = 1;
        printf(" BAD static %08x%08x local %08x%08x const %08x%08x run %08x%08x", (u32)(g >> 32), (u32)g, (u32)(l >> 32), (u32)l,
               (u32)(k >> 32), (u32)k, (u32)(v >> 32), (u32)v);
    }
    printf("\n");
}
static void chki(int n, int e, int sz, int sw, int v)
{
    if (e != v || sz != (v & 63) + 1 || sw != 1) {
        bad = 1;
        printf("%d BAD enum %d size %d case %d run %d\n", n, e, sz, sw, v);
    }
}""")
N = 12 + 8 * SIZE
tests = []
for i in range(N):
    leaves = []
    if R.random() < 0.55:
        e, pure = ie(R.randrange(1, 5))
        t = R.choice(INTS + ["float", "double"])
    else:
        e, pure, t = fe(R.randrange(1, 5)), 0, R.choice(["float", "double"])
        if R.random() < 0.3:
            t = R.choice(INTS)
            e = to_int(e, t)
    for n, lt, lit in leaves:
        print(f"static const {lt} k{n} = {lit}; static volatile {lt} v{n} = {lit};")
    print(f"static const {t} g{i} = ({t})({subst(e, 'c')});")
    body = [f"    {t} l = ({t})({subst(e, 'c')});", f"    {t} k = ({t})({subst(e, 'k')});", f"    {t} v = ({t})({subst(e, 'v')});",
            f"    chk({i}, bits_{t}(g{i}), bits_{t}(l), bits_{t}(k), bits_{t}(v));"]
    if pure:
        ice = f"(int)(({subst(e, 'c')}) & 0x7fffffff)"
        print(f"enum {{ e{i} = {ice} }};")
        print(f"static char z{i}[({ice} & 63) + 1];")
        label = ice if pure == 2 else f"e{i}"
        body += [f"    int x = (int)(({subst(e, 'v')}) & 0x7fffffff), sw = 0;", f"    switch (x) {{ case {label}: sw = 1; break; default: sw = 2; }}",
                 f"    chki({i}, e{i}, (int)sizeof z{i}, sw, x);"]
    print(f"static void t{i}(void)\n{{\n" + "\n".join(body) + "\n}")
print("int main(void)\n{")
for i in range(N):
    print(f"    t{i}();")
print('    if (bad) printf("BAD\\n");\n    return bad;\n}')
