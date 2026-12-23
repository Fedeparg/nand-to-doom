#!/usr/bin/env python3
"""Random loads and stores of several sizes into objects that may or may not be the same
(two pointer parameters, two globals, two locals that sometimes escape), with branches,
loops, calls that write behind the function's back and whole-object copies. No undefined
behaviour: unions for the different views, every index masked, unsigned arithmetic."""
import random, sys

seed = int(sys.argv[1]); R = random.Random(seed)
MEM = {"w": (4, "u32"), "h": (8, "u16"), "b": (16, "u8"), "i": (4, "int"), "s": (8, "short"), "c": (16, "signed char")}
OBJ = ["L0", "L1", "(*p)", "(*q)", "G0", "G1"]
X = ["x0", "x1", "x2", "x3"]

def obj():
    return R.choice(OBJ)

def lv(depth_vars):
    o = obj(); m = R.choice(list(MEM)); n = MEM[m][0]
    if R.random() < 0.6:
        idx = str(R.randrange(n))
    else:
        idx = "(%s & %d)" % (R.choice(X + depth_vars + ["i", "j"]), n - 1)
    return "%s.%s[%s]" % (o, m, idx)

def ex(d, dv):
    r = R.random()
    if d <= 0 or r < 0.3:
        k = R.random()
        if k < 0.4:
            return R.choice(X + dv)
        if k < 0.6:
            return "(u32)" + lv(dv)
        return "%du" % R.choice([0, 1, 2, 3, 5, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000, 0xffff, 0x12345678, 0x80000000, 0xffffffff, 0xdeadbeef])
    a = ex(d - 1, dv); b = ex(d - 1, dv)
    return "(%s %s %s)" % (a, R.choice(["+", "*", "^", "-", "&", "|"]), b)

def stmts(n, depth, dv, ind):
    out = []
    pad = "    " * ind
    for _ in range(n):
        r = R.random()
        if r < 0.30:
            l = lv(dv)
            out.append("%s%s = (%s)%s;" % (pad, l, MEM[l.split(".")[-1][0]][1], ex(2, dv)))
        elif r < 0.50:
            x = R.choice(X)
            out.append("%s%s = %s * 33u + (u32)%s;" % (pad, x, x, lv(dv)))
        elif r < 0.56:
            out.append("%s%s ^= %s;" % (pad, R.choice(X), ex(2, dv)))
        elif r < 0.64 and depth < 2:
            out.append("%sif (%s & %d) {" % (pad, ex(1, dv), R.choice([1, 2, 4])))
            out += stmts(R.randrange(1, 4), depth + 1, dv, ind + 1)
            if R.random() < 0.6:
                out.append("%s} else {" % pad)
                out += stmts(R.randrange(1, 3), depth + 1, dv, ind + 1)
            out.append("%s}" % pad)
        elif r < 0.72 and depth < 2 and len(dv) < 2:
            k = "k%d" % len(dv)
            bound = R.choice(["3", "4", "(n & 7)", "(u32)(j & 3)", "8"])
            out.append("%sfor (%s = 0; %s < %s; %s++) {" % (pad, k, k, bound, k))
            out += stmts(R.randrange(1, 4), depth + 1, dv + [k], ind + 1)
            out.append("%s}" % pad)
        elif r < 0.76:
            out.append("%sopaque(&%s);" % (pad, R.choice(["L0", "L1", "G0", "(*p)"])))
        elif r < 0.84:
            out.append("%stouch((int)%s);" % (pad, ex(1, dv)))
        elif r < 0.88:
            out.append("%s%s += peek((int)%s);" % (pad, R.choice(X), ex(1, dv)))
        elif r < 0.94:
            a, b = R.sample(OBJ, 2)
            out.append("%s%s = %s;" % (pad, a, b))
        elif r < 0.97:
            l = R.choice(["L0", "L1"]); o = R.choice(["(*p)", "(*q)", "G0", "G1"])
            ln = R.choice([1, 2, 3, 4, 6, 8])
            a = R.randrange(0, 17 - ln); b = R.randrange(0, 17 - ln)
            if R.random() < 0.5:
                out.append("%smemcpy(&%s.b[%d], &%s.b[%d], %d);" % (pad, l, a, o, b, ln))
            else:
                out.append("%smemcpy(&%s.b[%d], &%s.b[%d], %d);" % (pad, o, a, l, b, ln))
        else:
            m = R.choice(["h", "w", "b"]); n = MEM[m][0]; t = MEM[m][1]
            o = obj()
            out.append("%s{ %s *t = &%s.%s[%d]; *t = (%s)%s; %s = (%s)%s; %s += *t; }"
                       % (pad, t, o, m, R.randrange(n), t, ex(1, dv), lv(dv), "u8", ex(1, dv), R.choice(X)))
    return out

NF = 6
out = ["#include <stdio.h>", "#include <string.h>",
       "typedef unsigned char u8; typedef unsigned short u16; typedef unsigned u32;",
       "union U { u32 w[4]; u16 h[8]; u8 b[16]; int i[4]; short s[8]; signed char c[16]; };",
       "static union U G0, G1;", "static union U *saved = &G1;",
       "__attribute__((noinline)) static void opaque(union U *p) { saved = p; }",
       "__attribute__((noinline)) static void touch(int k) { saved->b[k & 15] += (u8)(1 + k); saved->w[(k >> 4) & 3] ^= 0x01010101u * (u32)k; }",
       "__attribute__((noinline)) static u32 peek(int k) { return saved->w[k & 3]; }",
       "static u32 mix(u32 h, const union U *u) { int k; for (k = 0; k < 4; k++) h = h * 31u + u->w[k]; return h; }", ""]
for f in range(NF):
    out.append("__attribute__((noinline)) static u32 f%d(union U *p, union U *q, u32 i, u32 j, u32 n)" % f)
    out.append("{")
    out.append("    union U L0 = { { 0x03020100u, 0x07060504u, 0x0b0a0908u, 0x0f0e0d0cu } }, L1 = { { 0xf3f2f1f0u, 0xf7f6f5f4u, 0xfbfaf9f8u, 0xfffefdfcu } };")
    out.append("    u32 x0 = i, x1 = j, x2 = n, x3 = 7, k0 = 0, k1 = 0;")
    out.append("    saved = &G1;")
    out += stmts(R.randrange(6, 14), 0, [], 1)
    out.append("    saved = &G1;")
    out.append("    x0 = x0 * 31u + L0.w[0]; x0 = x0 * 31u + L0.w[1]; x0 = x0 * 31u + L0.w[2]; x0 = x0 * 31u + L0.w[3];")
    out.append("    x1 = x1 * 31u + L1.w[0]; x1 = x1 * 31u + L1.w[1]; x1 = x1 * 31u + L1.w[2]; x1 = x1 * 31u + L1.w[3];")
    out.append("    return x0 ^ (x1 * 3u) ^ (x2 * 5u) ^ (x3 * 7u) ^ k0 ^ k1;")
    out.append("}")
    out.append("")
out += ["static volatile u32 vi[4] = { 0, 1, 6, 0x12345 }, vj[4] = { 0, 2, 5, 0xfffffff3u }, vn[4] = { 0, 3, 4, 7 };", "",
        "static void reset(void)", "{", "    int k;",
        "    for (k = 0; k < 16; k++) { G0.b[k] = (u8)(0x40 + k); G1.b[k] = (u8)(0x80 + 3 * k); }", "}", "",
        "int main(void)", "{", "    int c, v;", "    u32 r;",
        "    for (c = 0; c < 4; c++)", "        for (v = 0; v < 4; v++) {"]
for f in range(NF):
    out.append("            reset(); r = f%d(c & 1 ? &G1 : &G0, c & 2 ? &G1 : &G0, vi[v], vj[v], vn[v]);" % f)
    out.append('            printf("%d.%%d.%%d %%x %%x %%x\\n", c, v, r, mix(1, &G0), mix(2, &G1));' % f)
out += ["        }", "    return 0;", "}"]
print("\n".join(out))
