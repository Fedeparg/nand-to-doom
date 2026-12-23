#!/usr/bin/env python3
"""Random C programs aimed at the optimiser's memory analyses: address-taken locals,
pointers chosen in branches and loops, pointer arithmetic into arrays and structures,
byte access to every object, narrow types through every promotion path, calls that
receive addresses. usage: genmem.py SEED [SIZE] > prog.c

The programs have no undefined or unspecified behaviour (arithmetic is done in
unsigned types or on promoted narrow values that cannot overflow, indices are masked,
pointers always point to live objects of their type or are unsigned char pointers,
objects have no padding, nothing is read before it is written), except that integer
layout is assumed to be ILP32 little-endian two's complement. Every compiler and
option set must therefore print the same checksums."""
import random
import sys

seed = int(sys.argv[1])
SIZE = int(sys.argv[2]) if len(sys.argv) > 2 else 3
R = random.Random(seed)

TYPES = ["s8", "u8", "s16", "u16", "s32", "u32", "s64", "u64"]
BITS = {"s8": 8, "u8": 8, "s16": 16, "u16": 16, "s32": 32, "u32": 32, "s64": 64, "u64": 64}
NARROW = ["s8", "u8", "s16", "u16"]
SFIELDS = [("f", "s64"), ("c", "s32"), ("e", "s16"), ("b", "u16"), ("a", "s8"), ("d0", "u8"), ("w", "u32"), ("x", "u64")]
BITFIELDS = [("g", "u32"), ("h", "s32"), ("k", "u32")]          # 5, 11 and 16 bits
UMEMBERS = [("i", "s32", 0), ("u", "u32", 0), ("h", "s16", 2), ("uh", "u16", 2), ("b", "u8", 4), ("c", "s8", 4)]
WMEMBERS = [("q", "s64", 0), ("uq", "u64", 0), ("w", "u32", 2), ("sw", "s32", 2), ("h", "s16", 4), ("b", "u8", 8)]
CONSTS = [0, 1, 2, 3, 5, 7, 8, 15, 16, 31, 32, 63, 64, 100, 127, 128, 129, 255, 256, 257, 1000, 32767, 32768, 65535,
          65536, 0x12345678, 0x7fffffff, 0x80000000, 0x80000001, 0xfffffffe, 0xffffffff, 0xdeadbeef, 0xffff0000,
          0x00ff00ff, 0x100000000, 0x7fffffffffffffff, 0x8000000000000000, 0xffffffffffffffff, 0x123456789abcdef0]

PRELUDE = r"""#include <stdio.h>
#include <string.h>
typedef signed char s8; typedef unsigned char u8; typedef short s16; typedef unsigned short u16;
typedef int s32; typedef unsigned u32; typedef long long s64; typedef unsigned long long u64;
struct S { s64 f; u64 x; s32 c; u32 w; u32 g : 5; s32 h : 11; u32 k : 16; s16 e; u16 b; s8 a; u8 d0; u8 d[6]; };
union U { s32 i; u32 u; s16 h[2]; u16 uh[2]; u8 b[4]; s8 c[4]; };
union W { s64 q; u64 uq; u32 w[2]; s32 sw[2]; s16 h[4]; u8 b[8]; };
volatile u32 vz;
static u32 crc = 2166136261u;
static void mix(u64 v) { crc = (crc ^ (u32)v) * 16777619u; crc = (crc ^ (u32)(v >> 32)) * 16777619u; crc ^= crc >> 15; }
static void mixs(struct S *p) { int k; mix(p->f); mix(p->x); mix(p->c); mix(p->w); mix(p->g); mix(p->h); mix(p->k);
    mix(p->e); mix(p->b); mix(p->a); mix(p->d0); for (k = 0; k < 6; k++) mix(p->d[k]); }
static u32 udiv32(u32 a, u32 b) { return b ? a / b : a; }
static u32 urem32(u32 a, u32 b) { return b ? a % b : a; }
static s32 sdiv32(s32 a, s32 b) { return b == 0 || (a == (s32)0x80000000u && b == -1) ? a : a / b; }
static s32 srem32(s32 a, s32 b) { return b == 0 || (a == (s32)0x80000000u && b == -1) ? b : a % b; }
static u64 udiv64(u64 a, u64 b) { return b ? a / b : a; }
static u64 urem64(u64 a, u64 b) { return b ? a % b : a; }
static s64 sdiv64(s64 a, s64 b) { return b == 0 || (a == (s64)0x8000000000000000ull && b == -1) ? a : a / b; }
static s64 srem64(s64 a, s64 b) { return b == 0 || (a == (s64)0x8000000000000000ull && b == -1) ? b : a % b; }
"""


def const(ty):
    v = R.choice(CONSTS) if R.random() < 0.7 else R.getrandbits(R.choice([4, 8, 16, 32, 64]))
    if R.random() < 0.2:
        v = -v
    v &= (1 << BITS[ty]) - 1
    suffix = "ull" if BITS[ty] == 64 else "u"
    return f"({ty}){v:#x}{suffix}"


def lit(v, ty):
    return f"({ty}){v & ((1 << BITS[ty]) - 1):#x}{'ull' if BITS[ty] == 64 else 'u'}"


class Scope:
    """What a function body can name."""

    def __init__(self, glob):
        self.scalars = list(glob.scalars)       # (name, type): may be read, assigned, pointed to
        self.arrays = list(glob.arrays)         # (name, type, length): length a power of two
        self.structs = list(glob.structs)       # names of struct S objects (expressions)
        self.unions = list(glob.unions)         # (name, 'U' or 'W')
        self.ptrs = list(glob.ptrs)             # (name, pointee type): always valid
        self.sptrs = []                         # expressions of type struct S *
        self.bptrs = []                         # u8 pointers into objects
        self.counters = []                      # read-only names: (name, type)
        self.loop_depth = 0
        self.local_names = []                   # declarations
        self.final = []                         # statements that mix the locals
        self.ctypes = [R.choice(TYPES) for _ in range(3)]


class Glob:
    pass


EMPTY = Glob()      # for functions that only see their own objects
EMPTY.scalars, EMPTY.arrays, EMPTY.structs, EMPTY.unions, EMPTY.ptrs = [], [], [], [], []
G = Glob()
G.scalars = [(f"g{t}", t) for t in TYPES]
G.arrays = [("ga_" + t, t, 8) for t in ("u8", "s16", "s32", "u64")]
G.structs = ["gs"]
G.unions = [("gu", "U"), ("gw", "W")]
G.ptrs = []
MAXDEPTH = 3        # of expressions; lower in small functions, so that the optimiser sees through them
funcs = []          # (name, ret, [(kind, type)]) kind: 'v' value, 'p' pointer, 's' struct pointer, 'b' byte pointer
out = []


def index(sc, n, depth):
    r = R.random()
    if r < 0.25:
        return str(R.randrange(n))
    if r < 0.6 and sc.counters:
        c, _ = R.choice(sc.counters)
        k = R.choice([0, 0, 1, 3, n - 1])
        return f"(((u32){c} + {k}) & {n - 1})" if k else f"({c} & {n - 1})"
    return f"({expr(sc, 'u32', depth + 1)} & {n - 1})"


def lvalue(sc, depth=2, ty=None):
    """An assignable expression and its type; ty restricts to objects whose address has that pointee type."""
    cands = []
    for _ in range(6):
        r = R.random()
        if r < 0.22 and sc.scalars:
            cands.append(R.choice(sc.scalars))
        elif r < 0.42 and sc.arrays:
            a, t, n = R.choice(sc.arrays)
            cands.append((f"{a}[{index(sc, n, depth)}]", t))
        elif r < 0.60 and sc.ptrs:
            p, t = R.choice(sc.ptrs)
            cands.append((f"*{p}" if R.random() < 0.8 else f"{p}[0]", t))
        elif r < 0.75 and (sc.structs or sc.sptrs):
            f, t = R.choice(SFIELDS + ([] if ty else BITFIELDS) + [("d", "u8")])
            base = R.choice([s + "." for s in sc.structs] + [p + "->" for p in sc.sptrs])
            if f == "d":
                f = f"d[{R.randrange(6)}]"
            cands.append((base + f, t))
        elif r < 0.90 and sc.unions:
            u, kind = R.choice(sc.unions)
            m, t, n = R.choice(UMEMBERS if kind == "U" else WMEMBERS)
            cands.append((f"{u}.{m}[{R.randrange(n)}]" if n else f"{u}.{m}", t))
        elif sc.bptrs and not ty:
            cands.append((f"*{R.choice(sc.bptrs)}", "u8"))
    if ty:
        cands = [c for c in cands if c[1] == ty]
    elif not cands:
        cands = sc.scalars[:1]
    return R.choice(cands) if cands else None


def rvalue(sc, depth):
    if sc.counters and R.random() < 0.15:
        return R.choice(sc.counters)
    lv = lvalue(sc, depth)
    return lv if lv else (const("u32"), "u32")


def expr(sc, ty, depth=0):
    r = R.random()
    if depth >= MAXDEPTH or r < 0.12:
        return const(ty) if R.random() < 0.3 else f"({ty}){rvalue(sc, depth)[0]}"
    if r < 0.30:
        return f"({ty}){rvalue(sc, depth)[0]}"
    d = depth + 1
    if r < 0.48:        # wrap-around arithmetic
        D = R.choice(["u32", "u32", "u64"])
        op = R.choice(["+", "-", "*", "&", "|", "^"])
        return f"({ty})(({D}){expr(sc, R.choice(TYPES), d)} {op} ({D}){expr(sc, R.choice(TYPES), d)})"
    if r < 0.60:        # promoted narrow operands: no overflow possible
        t1, t2 = R.choice(NARROW), R.choice(NARROW)
        op = R.choice(["+", "-", "*", "&", "|", "^", "+", "-"])
        if op == "*" and t1 == "u16" and t2 == "u16":
            op = "-"
        return f"({ty})({expr(sc, t1, d)} {op} {expr(sc, t2, d)})"
    if r < 0.70:
        D = R.choice(["u32", "s32", "u64", "s64"])
        if R.random() < 0.5 or D[0] == "s":
            return f"({ty})(({D}){expr(sc, R.choice(TYPES), d)} >> ({expr(sc, 'u8', d)} & {BITS[D] - 1}))"
        return f"({ty})(({D}){expr(sc, R.choice(TYPES), d)} << ({expr(sc, 'u8', d)} & {BITS[D] - 1}))"
    if r < 0.80:
        t1 = R.choice(TYPES)
        t2 = t1 if R.random() < 0.6 else R.choice(TYPES)
        op = R.choice(["<", "<=", ">", ">=", "==", "!="])
        return f"({ty})({expr(sc, t1, d)} {op} {expr(sc, t2, d)})"
    if r < 0.86:
        D = R.choice(["u32", "s32", "u64", "s64"])
        fn = ("u" if D[0] == "u" else "s") + R.choice(["div", "rem"]) + D[1:]
        return f"({ty}){fn}({expr(sc, D, d)}, {expr(sc, D, d)})"
    if r < 0.92:
        t = R.choice(TYPES)
        return f"({ty})({expr(sc, 'u8', d)} ? {expr(sc, t, d)} : {expr(sc, t, d)})"
    if r < 0.96:
        t = R.choice(NARROW)
        return f"({ty})({R.choice(['-', '~', '!'])}{expr(sc, t, d)})"
    return f"({ty})({expr(sc, R.choice(TYPES), d)} {R.choice(['&&', '||'])} {expr(sc, R.choice(TYPES), d)})"


def target(sc, ty, depth=1):
    """An expression of type ty * that points to a live object."""
    r = R.random()
    same = [p for p, t in sc.ptrs if t == ty]
    if r < 0.15 and same:
        return R.choice(same)
    if r < 0.25 and depth < 3:
        return f"({expr(sc, 'u8', 2)} ? {target(sc, ty, depth + 1)} : {target(sc, ty, depth + 1)})"
    if r < 0.33:        # the other signedness of the same object: allowed aliasing
        other = ("u" if ty[0] == "s" else "s") + ty[1:]
        lv = lvalue(sc, 2, other)
        if lv:
            return f"({ty} *)" + ("&" + lv[0] if not lv[0].startswith("*") else lv[0][1:])
    arrs = [(a, n) for a, t, n in sc.arrays if t == ty]
    if r < 0.6 and arrs:
        a, n = R.choice(arrs)
        return f"&{a}[{index(sc, n, 2)}]" if R.random() < 0.6 else f"({a} + {index(sc, n, 2)})"
    lv = lvalue(sc, 2, ty)
    if lv:
        return "&" + lv[0] if not lv[0].startswith("*") else lv[0][1:]
    if arrs:
        return R.choice(arrs)[0]
    return "&g" + ty if ("g" + ty, ty) in sc.scalars else f"&fallback_{ty}"


def byte_target(sc):
    r = R.random()
    if r < 0.3 and sc.scalars:
        n, t = R.choice(sc.scalars)
        return f"((u8 *)&{n} + {R.randrange(BITS[t] // 8)})"
    if r < 0.55 and sc.arrays:
        a, t, n = R.choice(sc.arrays)
        return f"((u8 *){a} + {R.randrange(n * BITS[t] // 8)})"
    if r < 0.8 and sc.structs:
        return f"((u8 *)&{R.choice(sc.structs)} + {R.randrange(40)})"
    if sc.unions:
        u, kind = R.choice(sc.unions)
        return f"((u8 *)&{u} + {R.randrange(4 if kind == 'U' else 8)})"
    return "((u8 *)&gu32 + 1)" if not sc.scalars else f"((u8 *)&{sc.scalars[0][0]})"


def call(sc, pad):
    if not funcs:
        return []
    name, ret, params = R.choice(funcs[-3:] if R.random() < 0.7 else funcs)
    args = []
    for kind, t in params:
        if kind == "v":
            args.append(expr(sc, t, 1))
        elif kind == "p":
            args.append(target(sc, t))
        elif kind == "s":
            args.append(R.choice(["&" + s for s in sc.structs] + sc.sptrs + ["&gs"]))
        else:
            args.append(R.choice(sc.bptrs) if sc.bptrs and R.random() < 0.4 else byte_target(sc))
    lv = lvalue(sc)
    return [f"{pad}{{ {ret} t = {name}({', '.join(args)}); {lv[0]} = ({lv[1]})t; }}"]


def loop(sc, pad, budget, can_call):
    k = len(sc.counters)
    ct = sc.ctypes[k]
    c = f"i{k}"
    n = R.choice([1, 2, 3, 4, 5, 7, 8])
    form = R.randrange(9)
    head, tail, pre = "", [], []
    signed = ct[0] == "s"
    var_n = f"(({expr(sc, 'u32', 2)} & 7) + 1)"
    if form == 0:
        head = f"for ({c} = 0; {c} < {R.choice([str(n), var_n])}; {c}++)"
    elif form == 1:
        head = f"for ({c} = {n}; {c} > 0; {c}--)"
    elif form == 2 and signed:
        head = f"for ({c} = {n - 1}; {c} >= 0; {c}--)"
    elif form == 3:
        st = R.choice([1, 2, 3, 5])
        a = R.randrange(20)
        if signed and R.random() < 0.5:
            st, a = -st, a + 60
        hi = (1 << (BITS[ct] - (1 if signed else 0))) - 1
        if R.random() < 0.3 and st > 0:
            a = hi - n * st - R.randrange(3)        # ends just below the largest value
        head = f"for ({c} = {lit(a, ct)}; {c} != {lit(a + n * st, ct)}; {c} += {st})"
    elif form == 4:
        pre = [f"{pad}{c} = 0;"]
        head = "do"
        tail = [f"{pad}while (++{c} < {n});"]
    elif form == 5:
        pre = [f"{pad}{c} = {n};"]
        head = f"while ({c}--)"
    elif form == 6:
        hi = (1 << (BITS[ct] - (1 if signed else 0))) - 1 - R.randrange(1, 4)
        lo = hi - n + 1
        head = f"for ({c} = {lit(lo, ct)}; {c} <= {lit(hi, ct)}; {c}++)"
    elif form == 7 and sc.arrays:
        a, t, len_ = R.choice(sc.arrays)
        q = f"q{k}_{t}"
        m = R.randrange(1, len_ + 1)
        sc.counters.append((c, ct))
        sc.loop_depth += 1
        body = block(sc, pad + "    ", budget, can_call and sc.loop_depth < 2, extra=[(f"*{q}", t)])
        sc.loop_depth -= 1
        sc.counters.pop()
        if R.random() < 0.5:
            return [f"{pad}{c} = 0;", f"{pad}for ({q} = {a}; {q} != {a} + {m}; {q}++) {{"] + body + [f"{pad}    {c}++;", pad + "}"]
        return [f"{pad}{c} = 0;", f"{pad}for ({q} = {a} + {m}; {q} != {a}; ) {{", f"{pad}    --{q};"] + body + [f"{pad}    {c}++;", pad + "}"]
    else:
        head = f"for ({c} = 0; {c} < {n}; {c} += {R.choice([1, 1, 2, 3])})"
    sc.counters.append((c, ct))
    sc.loop_depth += 1
    body = block(sc, pad + "    ", budget, can_call and sc.loop_depth < 2)
    walkers = [(p, t) for p, t in sc.ptrs if not p.startswith("gp")]
    if walkers and R.random() < 0.4:    # a pointer that moves from one iteration to the next
        p, t = R.choice(walkers)
        first = f"*{p} = {expr(sc, t)};" if R.random() < 0.7 else f"mix(*{p});"
        body = [f"{pad}    {first}"] + body + [f"{pad}    {p} = {target(sc, t)};"]
    sc.loop_depth -= 1
    sc.counters.pop()
    return pre + [f"{pad}{head} {{"] + body + [pad + "}"] + tail


def stmt(sc, pad, budget, can_call, extra=()):
    r = R.random()
    if extra and r < 0.3:
        lv = R.choice(extra)
        if R.random() < 0.5:
            return [f"{pad}{lv[0]} = {expr(sc, lv[1])};"]
        dst = lvalue(sc)
        return [f"{pad}{dst[0]} = ({dst[1]})((u64){dst[0]} + (u64){lv[0]});"]
    if r < 0.30:
        lv = lvalue(sc)
        return [f"{pad}{lv[0]} = {expr(sc, lv[1])};"]
    if r < 0.38:        # compound assignment on a narrow or unsigned object
        lv = lvalue(sc)
        if lv[1] in ("s32", "s64"):
            return [f"{pad}{lv[0]} = {expr(sc, lv[1])};"]
        op = R.choice(["+=", "-=", "^=", "|=", "&=", "*=", "<<=", ">>="])
        rhs = expr(sc, R.choice(TYPES), 1)
        if op in ("<<=", ">>="):
            rhs = f"({rhs} & 7)"
            if op == "<<=":         # narrow values are promoted to int: keep the result in range
                return [f"{pad}{lv[0]} = ({lv[1]})(({'u64' if BITS[lv[1]] == 64 else 'u32'}){lv[0]} << {rhs});"]
        elif lv[1] in NARROW:       # the right side must not overflow int either
            rhs = expr(sc, R.choice(NARROW), 1)
            if op == "*=" and lv[1] == "u16":
                op = "+="
        elif op != "*=" or True:
            rhs = f"({'u64' if BITS[lv[1]] == 64 else 'u32'}){rhs}"
        return [f"{pad}{lv[0]} {op} {rhs};"]
    if r < 0.42 and lvalue(sc) and R.random() < 0.6:
        lv = lvalue(sc)
        if lv[1] not in ("s32", "s64") and "." not in lv[0] and "->" not in lv[0] or lv[1] in ("u8", "u16", "u32", "u64", "s8", "s16") and False:
            return [f"{pad}({lv[0]}){R.choice(['++', '--'])};"]
    if r < 0.55 and sc.ptrs:
        p, t = R.choice(sc.ptrs)
        if p.startswith("gp"):      # global pointers keep pointing to static objects
            arrs = [(a, n) for a, tt, n in G.arrays if tt == t]
            if arrs and R.random() < 0.7:
                a, n = R.choice(arrs)
                return [f"{pad}{p} = &{a}[{index(sc, n, 2)}];"]
            return [f"{pad}{p} = &g{t};"]
        return [f"{pad}{p} = {target(sc, t)};"]
    if r < 0.60 and sc.bptrs:
        if R.random() < 0.5:
            return [f"{pad}{R.choice(sc.bptrs)} = {byte_target(sc)};"]
        return [f"{pad}*{R.choice(sc.bptrs)} = {expr(sc, 'u8')};"]
    if r < 0.64 and sc.sptrs and sc.structs:
        p = R.choice(sc.sptrs)
        if not p.startswith("ps"):
            return [f"{pad}{p}->c = {expr(sc, 's32')};"]
        return [f"{pad}{p} = {expr(sc, 'u8', 2)} ? &{R.choice(sc.structs)} : &{R.choice(sc.structs)};"]
    if r < 0.68 and len(sc.structs) >= 2:
        a, b = R.sample(sc.structs, 2)
        return [f"{pad}{a} = {b};" if R.random() < 0.6 else f"{pad}memcpy(&{a}, &{b}, sizeof {a});"]
    if r < 0.72 and len(sc.arrays) >= 2:
        (a, t, n), (b, t2, n2) = R.sample(sc.arrays, 2)
        k = R.randrange(1, min(n * BITS[t], n2 * BITS[t2]) // 8 + 1)
        if R.random() < 0.3:
            return [f"{pad}memset({a}, {R.randrange(256)}, {R.randrange(1, n * BITS[t] // 8 + 1)});"]
        return [f"{pad}memcpy({a}, {b}, {k});"]
    if r < 0.80 and budget[0] > 0:
        budget[0] -= 1
        els = []
        body = block(sc, pad + "    ", budget, can_call)
        if R.random() < 0.5:
            els = [pad + "} else {"] + block(sc, pad + "    ", budget, can_call)
        return [f"{pad}if ({expr(sc, R.choice(TYPES), 1)}) {{"] + body + els + [pad + "}"]
    if r < 0.90 and budget[0] > 0 and len(sc.counters) < 3:
        budget[0] -= 2
        return loop(sc, pad, budget, can_call)
    if r < 0.96 and can_call:
        c = call(sc, pad)
        if c:
            return c
    if sc.loop_depth and R.random() < 0.5:
        return [f"{pad}if ({expr(sc, 'u8', 1)}) {R.choice(['break', 'continue'])};"]
    lv = rvalue(sc, 1)
    return [f"{pad}mix({lv[0]});"]


def block(sc, pad, budget, can_call, extra=()):
    lines = []
    for _ in range(R.randrange(1, 5)):
        lines += stmt(sc, pad, budget, can_call, extra)
    return lines


def function(k):
    global MAXDEPTH
    small = R.random() < 0.6
    MAXDEPTH = R.choice([1, 2]) if small else 3
    sc = Scope(G if not small or R.random() < 0.3 else EMPTY)
    name = f"f{k}"
    ret = R.choice(TYPES)
    params, decl, body = [], [], []
    for j in range(R.randrange(0, 4 if small else 5)):
        r = R.random()
        if r < 0.5 or (small and not sc.structs and r >= 0.8):
            t = R.choice(TYPES)
            params.append(("v", t))
            decl.append(f"{t} a{j}")
            sc.scalars.append((f"a{j}", t))
        elif r < 0.8:
            t = R.choice(TYPES)
            params.append(("p", t))
            decl.append(f"{t} *a{j}")
            sc.ptrs.append((f"a{j}", t))
        elif r < 0.9:
            params.append(("s", "S"))
            decl.append(f"struct S *a{j}")
            sc.sptrs.append(f"a{j}")
        else:
            params.append(("b", "u8"))
            decl.append(f"u8 *a{j}")
            sc.bptrs.append(f"a{j}")
    loc = []
    for j in range(R.randrange(1, 4) if small else R.randrange(2, 7)):
        t = R.choice(TYPES)
        vals = [n for n, kind in zip(decl, params) if kind[0] == "v"]
        init = f"({t}){R.choice(vals).split()[-1]}" if vals and R.random() < 0.5 else const(t)
        loc.append(f"    {t} l{j} = {init};")
        sc.scalars.append((f"l{j}", t))
        sc.final.append(f"mix(l{j});")
    for j in range(R.randrange(0, 2) if small else R.randrange(1, 4)):
        t = R.choice(TYPES)
        n = R.choice([2, 4, 4, 8])
        loc.append(f"    {t} r{j}[{n}] = {{{', '.join(const(t) for _ in range(n))}}};")
        sc.arrays.append((f"r{j}", t, n))
        sc.final.append(f"for (z = 0; z < {n}; z++) mix(r{j}[z]);")
    for j in range(R.randrange(0, 3) if not small else R.random() < 0.25):
        loc.append(f"    struct S s{j} = gs;")
        sc.structs.append(f"s{j}")
        sc.final.append(f"mixs(&s{j});")
    for j in range(R.randrange(0, 3) if not small else R.random() < 0.3):
        kind = R.choice("UW")
        loc.append(f"    union {kind} u{j} = {{{const('s32' if kind == 'U' else 's64')}}};")
        sc.unions.append((f"u{j}", kind))
        sc.final.append(f"mix(u{j}.{'u' if kind == 'U' else 'uq'});")
    ploc = []
    for j in range(R.randrange(1, 3) if small else R.randrange(1, 5)):
        t = R.choice([x[1] for x in sc.scalars] + [x[1] for x in sc.arrays])
        ploc.append(f"    {t} *p{j} = {target(sc, t)};")
        sc.ptrs.append((f"p{j}", t))
    for j in range(R.randrange(0, 2) if sc.structs else 0):
        ploc.append(f"    struct S *ps{j} = &{R.choice(sc.structs)};")
        sc.sptrs.append(f"ps{j}")
    for j in range(R.randrange(0, 3) if not small else R.random() < 0.3):
        ploc.append(f"    u8 *b{j} = {byte_target(sc)};")
        sc.bptrs.append(f"b{j}")
    budget = [SIZE + 2]
    for _ in range(R.randrange(2, 6) if small else R.randrange(3, 4 + 2 * SIZE)):
        body += stmt(sc, "    ", budget, not small or R.random() < 0.3)
    text = "\n".join(body)
    cdecl = [f"    {sc.ctypes[d]} i{d} = 0;" for d in range(3) if f"i{d}" in text]
    qdecl = [f"    {t} *q{d}_{t} = 0;" for d in range(3) for t in TYPES if f"q{d}_{t}" in text]
    out.append(f"static {ret} {name}({', '.join(decl) if decl else 'void'})\n{{")
    out.extend(loc + ploc + cdecl + qdecl + ["    int z;"])
    out.extend(body)
    out.extend("    " + s for s in sc.final)
    out.append("    (void)z;")
    out.append(f"    return {expr(sc, ret, 1)};\n}}\n")
    funcs.append((name, ret, params))


out.append(PRELUDE)
for n, t in G.scalars:
    out.append(f"{t} {n} = {const(t)};")
for a, t, n in G.arrays:
    out.append(f"{t} {a}[{n}] = {{{', '.join(const(t) for _ in range(n))}}};")
out.append("struct S gs = {-5, 0x1122334455667788ull, -100000, 0xcafef00du, 9, -700, 40000, -1234, 50000, -7, 200, {1, 2, 3, 4, 5, 6}};")
out.append("union U gu = {0x11223344};\nunion W gw = {0x0102030405060708ll};")
for t in ("u8", "s32"):
    out.append(f"{t} *gp{t} = &g{t};")
    G.ptrs.append((f"gp{t}", t))
out.append("".join(f"static {t} fallback_{t}; " for t in TYPES))
nf = R.randrange(4, 8 + 2 * SIZE)
for k in range(nf):
    function(k)
out.append("int main(void)\n{\n    int round, z;")
msc = Scope(G)
out.append("    for (round = 0; round < 3; round++) {")
for name, ret, params in funcs:
    args = []
    for kind, t in params:
        if kind == "v":
            args.append(f"({t})((u64){const(t)} + vz + round)")
        elif kind == "p":
            arrs = [a for a, tt, n in G.arrays if tt == t]
            args.append(f"&{arrs[0]}[round]" if arrs else f"&g{t}")
        elif kind == "s":
            args.append("&gs")
        else:
            args.append(f"(u8 *)&g{R.choice(TYPES)}")
    out.append(f"        mix({name}({', '.join(args)}));")
    out.append(f'        printf("{name} %u\\n", crc);')
out.append("    }")
for n, t in G.scalars:
    out.append(f"    mix({n});")
for a, t, n in G.arrays:
    out.append(f"    for (z = 0; z < {n}; z++) mix({a}[z]);")
out.append('    mixs(&gs); mix(gu.u); mix(gw.uq);\n    printf("end %u\\n", crc);\n    return 0;\n}')
print("\n".join(out))
