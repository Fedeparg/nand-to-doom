#!/usr/bin/env python3
"""Random expressions over narrow and wide integer types, no undefined behaviour.
Each is evaluated on inputs that arrive through volatile objects (run time) and with the
same inputs as constants (folded by the optimiser); the transcript must not depend on -O."""
import random, sys

seed = int(sys.argv[1]); R = random.Random(seed)
T = ["i8", "u8", "i16", "u16", "i32", "u32", "i64", "u64"]
BITS = {"i8": 8, "u8": 8, "i16": 16, "u16": 16, "i32": 32, "u32": 32, "i64": 64, "u64": 64}
K = [0, 1, 2, 3, 7, 8, 15, 16, 31, 32, 63, 64, 127, 128, 255, 256, 0x7fff, 0x8000, 0xffff, 0x10000,
     0x7fffffff, 0x80000000, 0xffffffff, 0x100000000, 0x7fffffffffffffff, 0x8000000000000000,
     0xffffffffffffffff, 0xff00, 0xff0000, 0xff000000, 0x55555555, 0xaaaaaaaa, 12345, 0x80, 0x8080, 5, 10, 100, 1000]

def const(t=None):
    t = t or R.choice(T)
    k = R.choice(K) if R.random() < 0.8 else R.getrandbits(R.choice([4, 8, 16, 32, 64]))
    if R.random() < 0.3:
        k = (1 << 64) - k
    k &= (1 << 64) - 1
    return "((%s)0x%xULL)" % (t, k)

def wide(t):
    return BITS[t] == 64

def expr(d, vars):
    """returns (text, type)"""
    r = R.random()
    if d <= 0 or r < 0.12:
        if R.random() < 0.6:
            v = R.choice(vars)
            return v
        t = R.choice(T)
        return (const(t), t)
    a, ta = expr(d - 1, vars)
    if r < 0.22:    # cast
        t = R.choice(T)
        return ("((%s)%s)" % (t, a), t)
    if r < 0.30:    # unary
        op = R.choice(["-", "~", "!"])
        if op == "!":
            return ("(!%s)" % a, "i32")
        ut = "u64" if wide(ta) else "u32"
        t = R.choice(T)
        return ("((%s)(%s(%s)%s))" % (t, op, ut, a), t)
    b, tb = expr(d - 1, vars)
    w = wide(ta) or wide(tb)
    ut = "u64" if w else "u32"
    st = "i64" if w else "i32"
    if r < 0.50:    # modular arithmetic
        op = R.choice(["+", "-", "*", "+", "-"])
        t = R.choice(T)
        return ("((%s)((%s)%s %s (%s)%s))" % (t, ut, a, op, ut, b), t)
    if r < 0.62:    # bitwise, in the promoted type
        op = R.choice(["&", "|", "^"])
        t = R.choice(T) if R.random() < 0.5 else ta
        return ("((%s)(%s %s %s))" % (t, a, op, b), t)
    if r < 0.74:    # shifts
        k = R.random()
        cnt = "(%s & %d)" % (b, 63 if wide(ta) else 31)
        if R.random() < 0.4:
            cnt = str(R.randrange(64 if wide(ta) else 32))
        if k < 0.4:
            t = "u64" if wide(ta) else "u32"
            return ("((%s)%s << %s)" % (t, a, cnt), t)
        if k < 0.7:
            t = "u64" if wide(ta) else "u32"
            return ("((%s)%s >> %s)" % (t, a, cnt), t)
        t = "i64" if wide(ta) else "i32"
        return ("((%s)%s >> %s)" % (t, a, cnt), t)
    if r < 0.86:    # comparisons, as C converts
        op = R.choice(["==", "!=", "<", "<=", ">", ">="])
        if R.random() < 0.3:
            c = const(ta)
            return ("(%s %s %s)" % (a, op, c), "i32")
        return ("(%s %s %s)" % (a, op, b), "i32")
    if r < 0.92:    # division by something that is neither 0 nor -1
        op = R.choice(["/", "%"])
        k = R.random()
        if k < 0.5:
            return ("((%s)%s %s (%s)((%s & 0xff) + 1))" % (ut, a, op, ut, b), ut)
        if k < 0.8:
            return ("((%s)%s %s (%s)((%s & 0xff) + 1))" % (st, a, op, st, b), st)
        return ("((%s)%s %s -(%s)((%s & 0x3f) + 2))" % (st, a, op, st, b), st)
    if r < 0.96:
        c, tc = expr(d - 1, vars)
        t = R.choice(T)
        return ("((%s)(%s ? %s : %s))" % (t, a, b, c), t)
    op = R.choice(["&&", "||"])
    return ("(%s %s %s)" % (a, op, b), "i32")

def value(t):
    k = R.choice(K) if R.random() < 0.7 else R.getrandbits(R.choice([4, 8, 16, 32, 64]))
    if R.random() < 0.3:
        k = (1 << 64) - k
    return k & ((1 << BITS[t]) - 1)

NF = 10
NIN = 8
out = ["#include <stdio.h>",
       "typedef signed char i8; typedef unsigned char u8; typedef short i16; typedef unsigned short u16;",
       "typedef int i32; typedef unsigned u32; typedef long long i64; typedef unsigned long long u64;", ""]
calls = []
for f in range(NF):
    pt = [R.choice(T) for _ in range(3)]
    vars = [("a", pt[0]), ("b", pt[1]), ("c", pt[2])]
    e, te = expr(R.choice([3, 4, 4, 5]), vars)
    out.append("__attribute__((noinline)) static u64 f%d(%s a, %s b, %s c) { return (u64)%s; }" % (f, pt[0], pt[1], pt[2], e))
    for n in range(NIN):
        vals = [value(t) for t in pt]
        lit = ["(%s)0x%xULL" % (t, v) for t, v in zip(pt, vals)]
        out.append("static volatile %s v%d_%d_a = %s; static volatile %s v%d_%d_b = %s; static volatile %s v%d_%d_c = %s;"
                   % (pt[0], f, n, lit[0], pt[1], f, n, lit[1], pt[2], f, n, lit[2]))
        out.append("static u64 k%d_%d(void) { %s a = %s; %s b = %s; %s c = %s; return (u64)%s; }"
                   % (f, n, pt[0], lit[0], pt[1], lit[1], pt[2], lit[2], e))
        calls.append('    r = f%d(v%d_%d_a, v%d_%d_b, v%d_%d_c); k = k%d_%d(); printf("%d.%d %%llx %%llx%%s\\n", r, k, r == k ? "" : " MISMATCH");'
                     % (f, f, n, f, n, f, n, f, n, f, n))
out += ["", "int main(void)", "{", "    u64 r, k;"] + calls + ["    return 0;", "}"]
print("\n".join(out))
