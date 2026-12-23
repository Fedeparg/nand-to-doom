#!/usr/bin/env python3
"""Random C programs aimed at control flow and calls: goto into and out of anything
(irreducible graphs), flags computed by && || ! ?: and tested later (jump threading over
phis), switches of every density (tables, negative and 64-bit cases, fall through,
continue and goto inside), loops with several exits, recursion, calls through pointers,
structures passed and returned by value, variadic calls with long long and double
arguments, more than eight arguments, frames from a few words to 12 KiB.
usage: genflow.py SEED [SIZE] > prog.c

No undefined behaviour and it ends: arithmetic wraps in unsigned types, indices are
reduced modulo the array, every backward jump, loop round and call spends 'fuel', every
variable is initialised where the function starts (a goto may skip anything else). The
programs do not depend on the data model."""
import random
import sys

seed = int(sys.argv[1])
SIZE = int(sys.argv[2]) if len(sys.argv) > 2 else 3
R = random.Random(seed * 15485863 + 11)

print(r"""#include <stdio.h>
#include <stdarg.h>
#include <string.h>
typedef signed char s8; typedef unsigned char u8; typedef short s16; typedef unsigned short u16;
typedef int s32; typedef unsigned u32; typedef long long s64; typedef unsigned long long u64;
struct S1 { s8 c; };
struct S2 { u32 a; u8 b; };
struct S3 { s64 x; u32 y[3]; s8 z; };
struct S4 { double d; u16 h; float f; };
volatile u32 vz;
static u32 g[16], calls;
static u32 crc = 2166136261u;
static void mix(u64 v) { crc = (crc ^ (u32)v) * 16777619u; crc = (crc ^ (u32)(v >> 32)) * 16777619u; crc ^= crc >> 15; }
static u32 va_mix(const char *fmt, ...)
{
    va_list ap; u32 s = 5;
    va_start(ap, fmt);
    for (; *fmt; fmt++) {
        if (*fmt == 'i') s = s * 31u + (u32)va_arg(ap, int);
        else if (*fmt == 'u') s = s * 33u + va_arg(ap, u32);
        else if (*fmt == 'l') { s64 x = va_arg(ap, s64); s = s * 35u + (u32)x + (u32)((u64)x >> 32); }
        else if (*fmt == 'd') { double d = va_arg(ap, double); s = s * 37u + (u32)(s32)(d * 4.0); }
        else if (*fmt == 'p') s = s * 39u + *va_arg(ap, u32 *);
        else if (*fmt == '2') { struct S2 t = va_arg(ap, struct S2); s = s * 41u + t.a + t.b; }
        else { struct S3 t = va_arg(ap, struct S3); s = s * 43u + (u32)t.x + t.y[1] + (u32)t.z; }
    }
    va_end(ap);
    return s;
}
static struct S1 mk1(u32 a) { struct S1 s; s.c = (s8)a; return s; }
static struct S2 mk2(u32 a, u32 b) { struct S2 s; s.a = a * 3u + b; s.b = (u8)(a ^ b); return s; }
static struct S3 mk3(u32 a, struct S2 p, s64 w)
{
    struct S3 s;
    s.x = (s64)((u64)w * 5u + p.a); s.y[0] = a; s.y[1] = p.b + a; s.y[2] = (u32)((u64)w >> 32); s.z = (s8)(a >> 3);
    return s;
}
static struct S4 mk4(u32 a, double d) { struct S4 s; s.d = d + (double)(a & 1023); s.h = (u16)a; s.f = (float)(a & 255) * 0.5f; return s; }
static u32 use3(struct S3 s, struct S1 t, double d, struct S4 q)
{
    return (u32)s.x ^ (u32)((u64)s.x >> 32) ^ s.y[0] ^ (s.y[1] << 3) ^ s.y[2] ^ (u32)s.z ^ (u32)t.c ^ (u32)(s32)(d * 2.0) ^ (u32)(s32)q.d ^ q.h ^ (u32)(s32)(q.f * 2.0f);
}
static u32 many(u32 a, s64 b, u8 c, double d, u32 e, s16 f, s64 h, u32 i, struct S2 j, u32 k, s64 l, float m, s8 n)
{
    return a + (u32)b * 3u + (u32)((u64)b >> 32) + c * 5u + (u32)(s32)d + e * 7u + (u32)f * 9u + (u32)h + (u32)((u64)h >> 29) + i * 11u + j.a + j.b
        + k * 13u + (u32)l + (u32)((u64)l >> 31) + (u32)(s32)(m * 2.0f) + (u32)n * 17u;
}
static u32 rec(u32 a, u32 depth)
{
    u32 loc[4];
    loc[0] = a; loc[1] = a * 3u; loc[2] = depth; loc[3] = a ^ depth;
    if (depth == 0) return a * 2654435761u;
    if (a & 1) return rec(a >> 1, depth - 1) + loc[a & 3];
    return rec(a * 5u + 1u, depth - 1) ^ rec(a + loc[1], depth >> 1) ^ loc[(a >> 1) & 3];
}
static u32 ticks;
static u32 small(u32 a, u32 b) { ticks += b; return a * 31u + (b ^ (a >> 3)); }
static s64 small64(s64 a, u32 b) { ticks ^= b; return (s64)((u64)a * 7u + b); }
/* through these the callee is unknown: not inlined, and a call in tail position stays one */
static u32 (*volatile vsmall)(u32, u32) = small;
static s64 (*volatile vsmall64)(s64, u32) = small64;
/* arguments on the stack, and a pointer into the caller's frame: neither may become a tail call */
static u32 big10(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 h, u32 i, u32 j, u32 k)
{
    volatile u32 pad[6];
    pad[0] = a + j; pad[1] = b ^ k; pad[2] = c; pad[3] = d + e; pad[4] = f; pad[5] = h - i;
    return pad[0] * 3u + pad[1] * 5u + pad[2] + pad[3] * 7u + pad[4] + pad[5] * 11u + j * 13u + k;
}
static u32 peek(u32 *p, u32 y)
{
    volatile u32 pad[12]; u32 i;
    for (i = 0; i < 12; i++) pad[i] = y + i * 0x01010101u;
    return *p + p[1] * 3u + pad[y % 12u];
}
static u32 (*volatile vbig10)(u32, u32, u32, u32, u32, u32, u32, u32, u32, u32) = big10;
static u32 (*volatile vpeek)(u32 *, u32) = peek;
/* returns nothing, takes nothing, and leaves other values in a0 and a1 */
static void tick(void) { ticks = (u32)vsmall64((s64)ticks * 5 + 3, 77u) ^ 0x5a5a5a5au; }
static void (*volatile vtick)(void) = tick;""")

NV = 6


class Fn:
    pass


def ex(f, d=0):
    """A u32 expression without side effects."""
    r = R.random()
    if d > 2 or r < 0.25:
        return R.choice([f"v{R.randrange(NV)}", f"v{R.randrange(NV)}", "(u32)w", "(u32)c8", "(u32)c16", "(u32)b0", "(u32)b1", "x", "y",
                         f"{R.choice([0, 1, 2, 3, 7, 8, 255, 256, 65535, 0x7fffffff, 0x80000000, 0xffffffff, R.getrandbits(32)])}u",
                         # the ends of what fits an instruction's immediate field
                         f"{R.choice([2047, 2048, 2049, 4095, 4096, 0xfffff800, 0xfffff7ff, 0xfffff801, 0x7ff, 0x800, 0xfffff000])}u",
                         f"g[{R.randrange(16)}]", "(u32)i0", "(u32)i1"])
    if r < 0.50:
        return f"({ex(f, d + 1)} {R.choice(['+', '-', '*', '^', '&', '|'])} {ex(f, d + 1)})"
    if r < 0.58:
        return f"({ex(f, d + 1)} {R.choice(['<<', '>>'])} ({ex(f, d + 1)} & 31))"
    if r < 0.64:
        return f"({ex(f, d + 1)} {R.choice(['/', '%'])} ({ex(f, d + 1)} | 1u))"
    if r < 0.72:
        return f"({cond(f, d + 1)} ? {ex(f, d + 1)} : {ex(f, d + 1)})"
    if r < 0.78:
        return f"(u32){cond(f, d + 1)}"
    if r < 0.84:
        return f"arr[{ex(f, d + 1)} % {f.n}u]"
    if r < 0.88:
        return f"g[{ex(f, d + 1)} & 15]"
    if r < 0.92:
        return f"(u32)({R.choice(['s8', 'u8', 's16', 'u16', 's32'])}){ex(f, d + 1)}"
    if r < 0.96:
        return f"(u32)((s32){ex(f, d + 1)} >> ({ex(f, d + 1)} & 31))"
    return f"(u32)(s32)((double)({ex(f, d + 1)} & 0xffffff) * 1.5 + (double)({ex(f, d + 1)} & 0xffff) * 0.25)"


def cond(f, d=0):
    r = R.random()
    if d > 2 or r < 0.35:
        k = R.randrange(6)
        if k == 0:
            return R.choice(["b0", "b1", "!b0", "!b1", "b2", "!b2"])
        if k == 1:
            return f"({ex(f, d + 1)} & {1 << R.randrange(6)}u)"
        if k == 2:
            return f"((s32){ex(f, d + 1)} {R.choice(['<', '<=', '>', '>='])} (s32){ex(f, d + 1)})"
        if k == 3:
            return f"(c8 {R.choice(['<', '>', '==', '!='])} {R.randrange(-128, 128)})"
        if k == 4:
            return f"(w {R.choice(['<', '>', '<=', '>='])} (s64){ex(f, d + 1)} - {R.randrange(1 << 20)})"
        return f"((double)({ex(f, d + 1)} & 255) {R.choice(['<', '>=', '==', '!='])} (float)({ex(f, d + 1)} & 255) * 0.5f)"
    if r < 0.60:
        return f"({ex(f, d + 1)} {R.choice(['<', '<=', '>', '>=', '==', '!='])} {ex(f, d + 1)})"
    if r < 0.80:
        return f"({cond(f, d + 1)} {R.choice(['&&', '||'])} {cond(f, d + 1)})"
    if r < 0.90:
        return f"!{cond(f, d + 1)}"
    return f"({cond(f, d + 1)} ? {cond(f, d + 1)} : {cond(f, d + 1)})"


def call(f):
    k = R.randrange(9)
    if k == 0 and f.k:
        return f"f{R.randrange(f.k)}({ex(f, 1)}, {ex(f, 1)})"
    if k == 1 and f.k:
        return f"tab[{ex(f, 1)} % {f.k}u]({ex(f, 1)}, {ex(f, 1)})"
    if k == 2:
        fmt = "".join(R.choice("iuldp23") for _ in range(R.randrange(1, 9)))
        args = {"i": lambda: f"(s8){ex(f, 2)}" if R.random() < 0.5 else f"(s32){ex(f, 2)}", "u": lambda: ex(f, 2),
                "l": lambda: f"(s64)((u64){ex(f, 2)} << 21 ^ {ex(f, 2)})", "d": lambda: f"(double)({ex(f, 2)} & 0xfffff) * 0.25",
                "p": lambda: f"&g[{ex(f, 2)} & 15]", "2": lambda: f"mk2({ex(f, 2)}, {ex(f, 2)})",
                "3": lambda: f"mk3({ex(f, 2)}, mk2(x, {ex(f, 2)}), w)"}
        return f"va_mix(\"{fmt}\", {', '.join(args[c]() for c in fmt)})"
    if k == 3:
        return f"use3(mk3({ex(f, 1)}, mk2({ex(f, 1)}, y), (s64)w), mk1({ex(f, 1)}), (double)({ex(f, 1)} & 0xffff) * 0.5, mk4({ex(f, 1)}, 1.25))"
    if k == 4:
        return (f"many({ex(f, 1)}, w, (u8){ex(f, 2)}, (double)({ex(f, 2)} & 0xffff), {ex(f, 2)}, (s16){ex(f, 2)}, (s64)((u64)w * 3u), {ex(f, 2)}, "
                f"mk2({ex(f, 2)}, x), {ex(f, 2)}, (s64){ex(f, 2)} - 5, (float)({ex(f, 2)} & 255) * 0.5f, (s8){ex(f, 2)})")
    if k == 5:
        return f"rec({ex(f, 1)}, {ex(f, 1)} & 3)"
    if k == 6:
        return f"mk2({ex(f, 1)}, {ex(f, 1)}).a"
    if k == 7:
        return f"(u32)mk3({ex(f, 1)}, mk2(1u, y), w).x"
    return f"(u32)(s32)mk4({ex(f, 1)}, 2.5).d"


def block(f, pad, depth, in_loop, n=None):
    out = []
    for _ in range(n if n is not None else R.randrange(1, 4)):
        out += stmt(f, pad, depth, in_loop)
    return out


def stmt(f, pad, depth, in_loop):
    r = R.random()
    p2 = pad + "    "
    out = []
    if R.random() < 0.10:                               # a label, anywhere
        f.nlabels += 1
        out.append(f"L{f.nlabels}: ;")
    if r < 0.22:
        k = R.randrange(8)
        if k < 3:
            out.append(f"{pad}v{R.randrange(NV)} {R.choice(['=', '=', '+=', '^=', '-='])} {ex(f)};")
        elif k == 3:
            out.append(pad + R.choice(["c8 = (s8)@;", "c16 = (s16)@;", "w = (s64)((u64)w * 3u + @);", "w = (s64)(s32)@;",
                                       "w = (s64)((u64)w ^ (u64)@ << 31);"]).replace("@", ex(f)))
        elif k == 4:
            out.append(f"{pad}arr[{ex(f, 1)} % {f.n}u] = {ex(f)};")
        elif k == 5:
            out.append(f"{pad}g[{ex(f, 1)} & 15] {R.choice(['=', '+=', '^='])} {ex(f)};")
        elif k == 6:
            out.append(f"{pad}mix(v{R.randrange(NV)}); mix((u64)w);")
        else:
            out.append(f"{pad}v{R.randrange(NV)} = {cond(f)} ? {ex(f, 1)} : {cond(f)} ? {ex(f, 1)} : {ex(f, 1)};")
    elif r < 0.34:                                      # a flag: a boolean that reaches its test through a phi
        out.append(f"{pad}b{R.randrange(3)} = {cond(f)};")
    elif r < 0.46:
        out.append(f"{pad}if ({cond(f)}) {{")
        out += block(f, p2, depth + 1, in_loop)
        if R.random() < 0.5:
            out.append(f"{pad}}} else {{")
            out += block(f, p2, depth + 1, in_loop)
        out.append(pad + "}")
    elif r < 0.56 and depth < 4:
        out += switch(f, pad, depth, in_loop)
    elif r < 0.68 and depth < 3:
        k = R.randrange(4)
        i = f"i{min(depth, 2)}"
        if k == 0:
            out.append(f"{pad}for ({i} = 0; {i} < {R.choice(['3', '5', '8', '(s32)(x & 7)', '(s32)(v1 & 3)'])} && fuel > 0; {i}++, fuel--) {{")
        elif k == 1:
            out.append(f"{pad}while ({cond(f)} && fuel-- > 0) {{")
        elif k == 2:
            out.append(f"{pad}do {{")
        else:
            out.append(f"{pad}for (;;) {{")
            out.append(f"{p2}if (fuel-- <= 0 || {cond(f)}) break;")
        out += block(f, p2, depth + 1, True)
        out.append(f"{pad}}}" + (f" while ({cond(f)} && fuel-- > 0);" if k == 2 else ""))
    elif r < 0.74 and in_loop:
        out.append(f"{pad}if ({cond(f)}) {R.choice(['break', 'continue'])};")
    elif r < 0.82:
        f.ngotos += 1
        out.append(f"{pad}if (fuel-- > 0 && {cond(f)}) goto @{f.ngotos}@;")
    elif r < 0.94:
        out.append(f"{pad}if (calls < 300u) {{ calls++; v{R.randrange(NV)} {R.choice(['=', '+=', '^='])} {call(f)}; }}")
    else:
        out.append(f"{pad}if ({cond(f)}) {{ mix(v{R.randrange(NV)}); return {ex(f)}; }}")
    return out


def switch(f, pad, depth, in_loop):
    p2 = pad + "    "
    k = R.randrange(7)
    if k == 0:
        sel, vals = f"({ex(f, 1)} & 7)", list(range(8))
    elif k == 1:
        m = R.choice([11, 17, 40])
        sel, vals = f"({ex(f, 1)} % {m}u)", list(range(m))
    elif k == 2:
        sel, vals = f"((s32)({ex(f, 1)} % 9u) - 4)", list(range(-4, 5))
    elif k == 3:
        sel, vals = ex(f, 1), [0, 1, 2, 3, 7, 8, 255, 256, 1000, 65535, 65536, 0x7fffffff, 0x80000000, 0xffffffff, 0xfffffffe]
        vals = [f"{v}u" for v in vals]
    elif k == 4:
        sel, vals = f"(s8){ex(f, 1)}", [-128, -127, -2, -1, 0, 1, 2, 64, 126, 127]
    elif k == 5:
        sel = f"(w ^ (s64)((u64){ex(f, 1)} << 29))"
        vals = ["0ll", "1ll", "-1ll", "0x100000000ll", "0x7fffffffll", "-0x80000000ll", "0xffffffffll", "0x20000000ll", "0x40000001ll", "-0x7fffffffffffffffll - 1"]
    else:
        base = R.choice([100, 1000, -50, 0x7fffffff - 36, -0x7fffffff - 1])
        sel, vals = f"((s32)({ex(f, 1)} % 37u) + {base})", [base + i for i in range(0, 37, R.choice([1, 2, 3, 9]))]
    R.shuffle(vals)
    vals = vals[:R.randrange(1, min(len(vals), 12) + 1)]
    out = [f"{pad}switch ({sel}) {{"]
    dflt = R.randrange(len(vals) + 2)
    for n, v in enumerate(vals):
        if n == dflt:
            out.append(f"{pad}default:")
            out += block(f, p2, depth + 1, in_loop, 1)
            if R.random() < 0.7:
                out.append(f"{p2}break;")
        out.append(f"{pad}case {v}:")
        if R.random() < 0.25 and n + 1 < len(vals):
            continue                                    # shares the next body
        out += block(f, p2, depth + 1, in_loop, R.randrange(1, 3))
        if R.random() < 0.75:
            out.append(f"{p2}break;")
    out.append(pad + "}")
    return out


def tails(k, wide):
    """A small function without locals in memory: calls in tail position, returns right
    after a call, values that must survive a call that takes no arguments."""
    t = "s64" if wide else "u32"
    c = lambda e: f"({t}){e}" if wide else e
    def callv():
        return R.choice(["tick();", "vtick();", "vtick();", "(void)small(y, (u32)x);", "(void)vsmall((u32)x, y);", "g[3] += y;",
                         "tick(); vtick();"])
    def ret():
        return R.choice(["x", "x", c("y"), c("(y + (u32)x)"), c("0u"), c("((u32)x ^ 1u)"), "z", "z"])
    def callr():
        own = [f"t{j}({a})" for j in range(k) if TW[j] == wide for a in ("x, y", "z, y + 1u")]
        if wide:
            return R.choice(["small64(x, y)", "vsmall64(x, y)", "vsmall64(z, (u32)x)", "(s64)vsmall(y, (u32)x)", "small64(z, 3u)"] + own)
        return R.choice(["small(x, y)", "vsmall(x, y)", "vsmall(y, x)", "vsmall(z, x)", "small(y, y)", "(u32)vsmall64((s64)y, x)",
                         "big10(x, y, z, x, y, z, x, y, z + 1u, x ^ 3u)", "vbig10(y, x, z, 1u, 2u, 3u, x, y, x + z, y)",
                         "peek(loc, y)", "vpeek(loc, x)"] + own)
    def test():
        return R.choice(["(u32)x & 4u", "(u32)x & 1u", "y & 2u", "(u32)x < y", "y == 0u", "x == z", "!(y & 8u)"])
    out = [f"static {t} t{k}({t} x, u32 y)", "{", f"    {t} z = {c('(y * 3u)')} + x;"]
    body_at = len(out)
    for _ in range(R.randrange(0, 4)):
        r = R.randrange(6)
        if r == 0:
            out.append(f"    if ({test()}) {{ {callv()} return {ret()}; }}")
        elif r == 1:
            out.append(f"    if ({test()}) return {callr()};")
        elif r == 2:
            out.append(f"    {R.choice(['x', 'z'])} = {c('((u32)x * 3u + y)')};")
        elif r == 3:
            out.append(f"    if ({test()}) {callv()}")
        elif r == 4:
            out.append(f"    {callv()}")
        else:
            out.append(f"    if ({test()}) {{ z = {callr()}; return {ret()}; }}")
    out.append("    " + R.choice([f"{callv()} return {ret()};", f"{callv()} return {ret()};", f"return {callr()};", f"return {ret()};"]))
    out.append("}")
    if any("loc" in l for l in out):                   # only then: a local in memory rules tail calls out
        out.insert(body_at, "    u32 loc[2]; loc[0] = (u32)x * 5u + y; loc[1] = y ^ 0x55u;")
    return out


NT = 4 + SIZE
TW = [R.random() < 0.3 for _ in range(NT)]
for k in range(NT):
    print("\n".join(tails(k, TW[k])))
    t = "s64" if TW[k] else "u32"
    print(f"static {t} (*volatile vt{k})({t}, u32) = t{k};")
def sweep(k):
    """A switch alone in a function, called with every value from below its lowest case to
    above its highest: the ends of jump tables and of the comparison trees."""
    kind = R.randrange(5)
    if kind == 0:                                       # dense: a table
        base = R.choice([0, 1, 5, -3, 100, 2040, -2052, 0x7fffffff - 14, -0x7fffffff - 1])
        vals = [base + i for i in range(R.randrange(6, 15)) if R.random() < 0.85]
    elif kind == 1:                                     # two dense runs and stragglers
        base = R.choice([0, -20, 1000, 4090])
        vals = list(range(base, base + 7)) + list(range(base + 20, base + 28)) + [base + 60, base + 61]
    elif kind == 2:                                     # sparse: a tree
        base = R.choice([-40, 0, 7, 2000])
        vals = sorted({base + R.randrange(60) for _ in range(R.randrange(4, 12))})
    elif kind == 3:                                     # stride
        base, step = R.choice([0, -8, 3]), R.choice([2, 3, 4])
        vals = [base + step * i for i in range(R.randrange(6, 12))]
    else:                                               # both signs around zero
        vals = [v for v in range(-6, 7) if R.random() < 0.7] or [0]
    vals = vals or [0]
    lo, hi = min(vals) - 3, max(vals) + 3
    lo, hi = max(lo, -0x7fffffff - 1), min(hi, 0x7fffffff)
    order = vals[:]
    R.shuffle(order)
    out = [f"static u32 sw{k}(s32 x, u32 y)", "{", f"    switch (x) {{"]
    dflt = R.randrange(len(order) + 2)
    for n, v in enumerate(order):
        if n == dflt:
            out.append(f"    default: y += {R.getrandbits(12)}u; {R.choice(['break;', 'break;', ''])}")
        lit = "(-0x7fffffff - 1)" if v == -0x80000000 else str(v)
        out.append(f"    case {lit}: " + R.choice([f"y ^= {R.getrandbits(16)}u; break;", f"y = y * 3u + {n}u; break;", f"return y + {n}u;",
                                                 f"y += {n}u;", ""]))
    out += ["    }", f"    return y * 7u + {R.getrandbits(8)}u;", "}"]
    return out, lo, hi


def far(k):
    """Bodies of three to eight kilobytes of code under one condition: branches on both sides of
    what a conditional branch reaches. Every line ends in a store to a global, so that the
    optimiser cannot shrink the body to nothing (the first version was this long at -O0 only)."""
    def body(n):
        return [f"        v{R.randrange(4)} = v{R.randrange(4)} * {R.choice([3, 5, 9, 2049])}u + g[{R.randrange(16)}] + {R.getrandbits(11)}u;"
                f" g[{R.randrange(16)}] ^= v{R.randrange(4)};"
                for _ in range(n)]
    out = [f"static u32 far{k}(u32 x, u32 y)", "{", "    u32 v0 = x, v1 = y, v2 = x ^ y, v3 = 7u, n = 0;"]
    for _ in range(R.randrange(1, 3)):
        r = R.randrange(4)
        n = R.randrange(120, 330)
        if r == 0:
            out += [f"    if (v{R.randrange(4)} & {1 << R.randrange(4)}u) {{"] + body(n) + ["    }"]
        elif r == 1:
            out += [f"    if (v{R.randrange(4)} & 1u) {{"] + body(n) + ["    } else {"] + body(R.randrange(120, 330)) + ["    }"]
        elif r == 2:
            out += [f"    while (n++ < 2u && (v{R.randrange(4)} & 6u) != 4u) {{"] + body(n) + ["    }"]
        else:
            out += ["    do {"] + body(n) + [f"    }} while (n++ < 2u && (v{R.randrange(4)} & 3u));"]
    out += ["    return v0 ^ v1 ^ v2 ^ v3;", "}"]
    return out


NS = 2 + SIZE // 2
SW = []
for k in range(NS):
    text, lo, hi = sweep(k)
    print("\n".join(text))
    SW.append((lo, hi))
NF = 1 if R.random() < 0.35 else 0
for k in range(NF):
    print("\n".join(far(k)))
nf = 3 + SIZE
for k in range(nf):
    f = Fn()
    f.k, f.nlabels, f.ngotos = k, 0, 0
    f.n = R.choice([4, 4, 16, 16, 100, 600, 1100, 3000, R.randrange(480, 520), R.randrange(480, 520)])   # frames around 2 KiB too
    body = block(f, "    ", 0, False, R.randrange(3, 6 + SIZE))
    if f.nlabels == 0:
        f.nlabels = 1
        body.append("L1: ;")
    text = "\n".join(body)
    for n in range(1, f.ngotos + 1):
        text = text.replace(f"@{n}@", f"L{R.randrange(1, f.nlabels + 1)}")
    print(f"static u32 f{k}(u32 x, u32 y)\n{{")
    print(f"    u32 {', '.join(f'v{i} = {R.choice(['x', 'y', 'x ^ y', str(R.getrandbits(16)) + 'u', 'x + ' + str(i) + 'u'])}' for i in range(NV))};")
    print("    s64 w = (s64)(((u64)x << 32) | y) >> 7; s8 c8 = (s8)x; s16 c16 = (s16)y; int b0 = x > y, b1 = (x & 1) != 0, b2 = 0;")
    print(f"    s32 i0 = 0, i1 = 0, i2 = 0, fuel = {R.choice([20, 40, 80])};")
    print(f"    u32 arr[{f.n}];")
    print(f"    for (i0 = 0; i0 < {f.n}; i0++) arr[i0] = (u32)i0 * {R.getrandbits(16) | 1}u + x;")
    print("    i0 = 0;")
    print(text)
    print(f"    mix(arr[{R.randrange(f.n)}]); mix(v0); mix(v1); mix((u64)w); mix((u32)c8); mix((u32)c16); mix((u32)(b0 + 2 * b1 + 4 * b2)); mix((u32)i0 + (u32)i1 + (u32)i2);")
    print(f"    return v2 ^ v3 ^ (v4 << 1) ^ (v5 >> 1);\n}}")
    if k == 0:
        print(f"static u32 (*tab[{nf}])(u32, u32);")
print("int main(void)\n{\n    u32 r, i;")
for k in range(nf):
    print(f"    tab[{k}] = f{k};")
print("    for (r = 0; r < 6; r++) {\n        for (i = 0; i < 16; i++) g[i] = i * 2654435761u + r + vz;\n        calls = 0;")
for k in range(nf):
    print(f"        mix(f{k}(r * {R.getrandbits(20) | 1}u + vz, {R.choice(['r', 'r * 7u', '0u', '0xffffffffu - r', str(R.getrandbits(32)) + 'u'])} + vz));")
for k in range(NT):
    a = "(s64)(r * 0x10001u + i) - 3" if TW[k] else "r + i"
    print(f"        for (i = 0; i < 8; i++) {{ mix((u64)t{k}({a}, i * {R.choice([1, 3, 5])}u + vz)); mix((u64)vt{k}({a}, (i ^ r) + vz)); }}")
print('        mix(ticks);')
for k, (lo, hi) in enumerate(SW):
    lit = "(-0x7fffffff - 1)" if lo == -0x80000000 else str(lo)
    print(f"        if (r < 2) for (i = 0; i <= {hi - lo}u; i++) mix(sw{k}((s32)((u32){lit} + i), i + r + vz));")
    print(f"        mix(sw{k}((s32)(r * 0x9e3779b9u), vz)); mix(sw{k}((s32)(0x80000000u + r), 1u)); mix(sw{k}(0x7fffffff - (s32)r, 2u));")
for k in range(NF):
    print(f"        mix(far{k}(r + vz, r * 3u)); mix(far{k}(r * 0x10001u + 1u, vz));")
print('        for (i = 0; i < 16; i++) mix(g[i]);\n        printf("%u %u\\n", r, crc);\n    }\n    return 0;\n}')
