#!/usr/bin/env python3
"""Random C programs aimed at the loop optimisations: counted loops over arrays with
every shape of bounds, step, direction and counter type, indices that are induction
variables (so that tests are rewritten on addresses), invariant loads next to stores
and calls that may change them, pointers that walk arrays, early exits, counters that run
next to the ends of their type or through zero (the index is the counter less a
constant), narrow counters that wrap, loops whose test is always true and leave by break.
usage: genloop.py SEED [SIZE] > prog.c

No undefined behaviour: every index stays inside its array (bounds are clamped to
0..64 and the arrays have 16 spare elements at both ends), arithmetic on values wraps in
unsigned types, signed counters never overflow. The programs do not depend on the data
model: the host prints the same transcript (run-gen --validate keeps it for run-diff). Functions are called with arrays that overlap
in every way, so the order of loads and stores matters."""
import random
import sys

seed = int(sys.argv[1])
SIZE = int(sys.argv[2]) if len(sys.argv) > 2 else 3
R = random.Random(seed * 7919 + 1)

ARRAYS = {"s8": "A8", "u8": "U8", "s16": "A16", "u16": "U16", "s32": "A32", "u32": "U32", "s64": "A64"}
PRELUDE = r"""#include <stdio.h>
#include <string.h>
typedef signed char s8; typedef unsigned char u8; typedef short s16; typedef unsigned short u16;
typedef int s32; typedef unsigned u32; typedef long long s64; typedef unsigned long long u64;
struct P { s32 x; s16 y; u8 z; s8 w; };
struct Q { s32 a; u32 b; s32 c; };
static s8 a8_[96]; static u8 u8_[96]; static s16 a16_[96]; static u16 u16_[96]; static s32 a32_[96], b32_[96];
static u32 u32_[96]; static s64 a64_[96]; static struct P ap_[96]; static struct Q aq_[96]; static s32 M[8][8];
static u8 W8[256]; static s32 W32[256];
#define A8 (a8_ + 16)
#define U8 (u8_ + 16)
#define A16 (a16_ + 16)
#define U16 (u16_ + 16)
#define A32 (a32_ + 16)
#define B32 (b32_ + 16)
#define U32 (u32_ + 16)
#define A64 (a64_ + 16)
#define AP (ap_ + 16)
#define AQ (aq_ + 16)
volatile u32 vz;
static u32 crc = 2166136261u;
static void mix(u64 v) { crc = (crc ^ (u32)v) * 16777619u; crc = (crc ^ (u32)(v >> 32)) * 16777619u; crc ^= crc >> 15; }
static s32 h1(s32 x) { return (s32)((u32)x * 3u + 1u); }
static void h2(s32 *p) { *p = (s32)((u32)*p + 5u); }
static s32 h3(const s32 *p, s32 i) { return p[i]; }
static void h4(s32 *p, s32 v) { p[0] = v; }
static s32 (*volatile opaque)(s32) = h1;
static void h5(s32 k)       /* changes every array a little: nothing read from them is the same after a call */
{
    int i;
    for (i = 16; i < 80; i++) {
        a32_[i] = (s32)((u32)a32_[i] + ((u32)k | 1u)); b32_[i] ^= 0x10001; u16_[i]++; a8_[i]--; u32_[i] += 3u; a16_[i] ^= 5;
        a64_[i] ^= 0x100000001ll; ap_[i].x ^= 9; aq_[i].b += 1u;
    }
}
static void (*volatile hidden)(s32) = h5;
static void fill(u32 k)
{
    int i, j;
    for (i = 0; i < 96; i++) {
        u32 v = (u32)i * 2654435761u + k * 40503u;
        a8_[i] = (s8)(v >> 7); u8_[i] = (u8)(v >> 11); a16_[i] = (s16)(v >> 5); u16_[i] = (u16)(v >> 9);
        a32_[i] = (s32)v; b32_[i] = (s32)(v ^ 0x5a5a5a5au); u32_[i] = v * 3u; a64_[i] = (s64)(((u64)v << 29) ^ v);
        ap_[i].x = (s32)(v + 1u); ap_[i].y = (s16)(v >> 3); ap_[i].z = (u8)(v >> 13); ap_[i].w = (s8)(v >> 17);
        aq_[i].a = (s32)(v * 5u); aq_[i].b = v >> 1; aq_[i].c = (s32)~v;
    }
    for (i = 0; i < 8; i++) for (j = 0; j < 8; j++) M[i][j] = (s32)((u32)(i * 8 + j) * 2246822519u + k);
    for (i = 0; i < 256; i++) { W8[i] = (u8)((u32)i * 37u + k); W32[i] = (s32)((u32)i * 2654435761u ^ k); }
    u8_[16 + 64] = 0;
}
static void sum(void)
{
    int i, j;
    for (i = 0; i < 96; i++) { mix(a8_[i]); mix(u8_[i]); mix(a16_[i]); mix(u16_[i]); mix(a32_[i]); mix(b32_[i]); mix(u32_[i]);
        mix(a64_[i]); mix(ap_[i].x); mix(ap_[i].y); mix(ap_[i].z); mix(ap_[i].w); mix(aq_[i].a); mix(aq_[i].b); mix(aq_[i].c); }
    for (i = 0; i < 8; i++) for (j = 0; j < 8; j++) mix(M[i][j]);
    for (i = 0; i < 256; i++) { mix(W8[i]); mix(W32[i]); }
}
"""
out = [PRELUDE]


class Fn:
    def __init__(self):
        self.arrs = []          # (expression of the element 0, element type or 'P'/'Q')
        self.ivars = []         # counters in scope: (expression within 0 .. 64, depth of its loop)
        self.depth = 0
        self.decls = {}         # name -> type of the counters used


def elem(f, idx):
    """An lvalue made of an array element at index idx, and its integer type."""
    base, t = R.choice(f.arrs)
    if t == "P":
        m, mt = R.choice([("x", "s32"), ("y", "s16"), ("z", "u8"), ("w", "s8")])
        return f"{base}[{idx}].{m}", mt
    if t == "Q":
        m, mt = R.choice([("a", "s32"), ("b", "u32"), ("c", "s32")])
        return f"{base}[{idx}].{m}", mt
    return f"{base}[{idx}]", t


def index(f, v):
    """An index within -8 .. 71 built from counter v, which is within 0 .. 64."""
    name = v[0]
    r = R.random()
    if r < 0.5:
        return name
    if r < 0.7:
        return f"{name} {R.choice(['+', '-'])} {R.randrange(1, 8)}"
    if r < 0.78:
        return f"64 - {name}"
    if r < 0.84:
        return f"{name} / 2"
    if r < 0.9:
        return f"({name} * {R.choice([3, 5, 7])} & 63)"
    if r < 0.95:
        return f"({name} ^ 1)"
    return str(R.randrange(-8, 72))


def value(f, depth=0):
    """A side-effect-free expression of type u32."""
    r = R.random()
    if depth > 2 or r < 0.2:
        if r < 0.06:           # an element that does not move: invariant unless something in the loop writes it
            return f"(u32){elem(f, str(R.randrange(0, 64)))[0]}"
        return R.choice(["s", "(u32)t", "n", "m", f"{R.randrange(1, 1000)}u"] + [f"(u32){v[0]}" for v in f.ivars])
    if r < 0.55 and f.ivars:
        lv, _ = elem(f, index(f, R.choice(f.ivars)))
        return f"(u32){lv}"
    if r < 0.65:
        return f"(u32){elem(f, str(R.randrange(-8, 72)))[0]}"
    if r < 0.85:
        return f"({value(f, depth + 1)} {R.choice(['+', '-', '*', '^', '&', '|'])} {value(f, depth + 1)})"
    if r < 0.9:
        return f"({value(f, depth + 1)} >> {R.randrange(1, 31)})"
    if r < 0.95:
        return f"(u32)({value(f, depth + 1)} < {value(f, depth + 1)})"
    return f"(u32)((s32){value(f, depth + 1)} >> {R.randrange(1, 31)})"


def stmt(f, pad, budget):
    r = R.random()
    v = R.choice(f.ivars) if f.ivars else None
    if v is None:
        if r < 0.5 and budget[0] > 0:
            return loop(f, pad, budget)
        if r < 0.75:
            lv, t = elem(f, str(R.randrange(-8, 72)))
            return [f"{pad}{lv} = ({t}){value(f)};"]
        return [f"{pad}s = s * 31u + {value(f)};"]
    if r < 0.22:
        lv, t = elem(f, index(f, v))
        return [f"{pad}{lv} = ({t}){value(f)};"]
    if r < 0.32:
        lv, t = elem(f, index(f, v))
        op = R.choice(["+=", "-=", "^=", "|=", "&="])
        if t in ("s32", "s64"):
            return [f"{pad}{lv} = ({t})(({'u64' if t == 's64' else 'u32'}){lv} + {value(f)});"]
        return [f"{pad}{lv} {op} ({t}){value(f, 1)};"]
    if r < 0.5:
        return [f"{pad}s {R.choice(['+=', '^=', '-='])} {value(f)};" if R.random() < 0.6 else f"{pad}s = s * 31u + {value(f)};"]
    if r < 0.56:
        return [f"{pad}t = (s64)((u64)t + (u64)(s64)(s32){value(f)} * (u64)(s64){v[0]});"]
    if r < 0.64:
        body = stmt(f, pad + "    ", budget)
        els = [pad + "} else {"] + stmt(f, pad + "    ", budget) if R.random() < 0.4 else []
        return [f"{pad}if ({value(f, 1)} & {R.choice([1, 2, 3, 4, 8])}) {{"] + body + els + [pad + "}"]
    if r < 0.70:
        return [f"{pad}if ({value(f, 1)} % {R.choice([5, 7, 11, 13])}u == 0) {R.choice(['break', 'continue'])};"]
    if r < 0.80:
        k = R.randrange(4)
        s32s = [b for b, t in f.arrs if t == "s32"]
        if k == 0 or not s32s:
            if R.random() < 0.5:
                return [f"{pad}{R.choice(['h5', 'hidden', 'hidden'])}((s32){value(f, 1)});"]
            return [f"{pad}s += (u32){R.choice(['h1', 'opaque'])}((s32){value(f, 1)});"]
        a = R.choice(s32s)
        if k == 1:
            return [f"{pad}h2(&{a}[{index(f, v)}]);"]
        if k == 2:
            return [f"{pad}s ^= (u32)h3({a}, {index(f, v)});"]
        return [f"{pad}h4({a} + ({index(f, v)}), (s32){value(f, 1)});"]
    if r < 0.86 and f.depth < 3 and budget[0] > 0:
        return loop(f, pad, budget)
    if r < 0.93:        # element to element, the usual overlapping copies
        (lv, t), (rv, _) = elem(f, index(f, v)), elem(f, index(f, v))
        return [f"{pad}{lv} = ({t}){rv};"]
    return [f"{pad}mix(s);"]


def bound(f, lo, hi):
    """Two expressions a, b within lo .. hi; a <= b holds unless the first is a number and
    the second is 'm' (then loops that count with != get a guard)."""
    r = R.random()
    if r < 0.3:
        a = R.randrange(lo, hi + 1)
        return str(a), str(R.randrange(a, hi + 1))
    if r < 0.55:
        return "0", R.choice(["n", "m"])
    if r < 0.75:
        return "n", "m"
    if r < 0.85:
        return "n", "64"
    return str(R.randrange(lo, 9)), "m"


CTYPE = {"": "s32", "u": "u32", "l": "s64", "c": "u8", "h": "s16", "2": "s32"}
# where a counter may run instead of 0 .. 64: at the top of its type, at the bottom, through zero
# (or through 2^31, 2^32); the last one of the first group ends exactly at the maximum
OFFSETS = {"": [0x7fffffbf, 0x80000001, 0xffffffe0], "u": [0xffffffbf, 0xffffffe0, 0x7fffffe0],
           "l": [0x7fffffffffffffbf, 0xffffffe0, 0xffffffffffffffe0, 0x7fffffe0, 0x8000000000000001],
           "c": [191], "h": [32703, 0xffff8001, 0xffffffe0]}


def loop(f, pad, budget):
    budget[0] -= 1
    d = f.depth
    kind = R.choice(["", "", "u", "u", "l", "c", "h"])       # s32, u32, s64, u8 and s16 counters
    name = "ijk"[d] + kind
    f.decls[name] = CTYPE[kind]
    signed = kind in ("", "l", "h")
    lo, hi = bound(f, 0, 64)
    loose = hi == "m" and lo.isdigit() and lo != "0"
    st = R.choice([1, 1, 1, 2, 3, 4])
    form = R.choice([0, 0, 0, 1, 2, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12])
    if form == 0 and st > 1 and R.random() < 0.5:   # numbers at both ends, most often not a whole number of steps apart
        a = R.randrange(0, 60)
        lo, hi = str(a), str(R.randrange(a, 65))
    off = R.choice(OFFSETS[kind]) if R.random() < 0.3 and form != 8 else None
    if form == 11 and off == OFFSETS[kind][0]:      # ++ after the only round would pass the largest value
        off = None
    if form == 2 and off == OFFSETS[kind][0] and R.random() < 0.6:
        off += 1                                    # i <= the largest value: always true
    wide = "u64" if kind == "l" else "u32"
    if off is None:
        def at(e, less=0):          # the value of the counter for index e (- less)
            c = {"": "(s32)", "u": "", "l": "(s64)", "c": "(u8)", "h": "(s16)"}[kind]
            return f"{c}{e}" if not less else f"{c}({e} - {less})"
        var = name if kind != "u" else f"(s32){name}"        # no index arithmetic in unsigned
    else:
        st = 1

        def at(e, less=0):
            return f"({CTYPE[kind]})(({wide}){e} + {off:#x}u{'ll' if kind == 'l' else ''}{f' - {less}u' if less else ''})"
        k = f"({CTYPE[kind]}){off:#x}u{'ll' if kind == 'l' else ''}"
        var = {"": f"(s32)((u32){name} - (u32){k})", "u": f"(s32)({name} - {k})", "l": f"(s32)((u64){name} - (u64){k})",
               "c": f"({name} - {off})", "h": f"(s32)((u32){name} - (u32){k})"}[kind]
    post, pre, last = [], [], []
    others = []
    if form == 0:
        head = f"for ({name} = {at(lo)}; {name} < {at(hi)}; {name}{'++' if st == 1 else f' += {st}'})"
    elif form == 1:
        head = f"for ({name} = {at(lo)}; {name} != {at(hi)}; {name}++)"
        if loose:
            pre = [f"{pad}if ({lo} <= {hi})"]
    elif form == 2:         # i <= hi - 1; when that is the largest value of the type the loop leaves by break
        pre = [f"{pad}if ({hi} > {lo})"]
        head = f"for ({name} = {at(lo)}; {name} <= {at(hi, 1)}; {name}++)"
        if off is not None:
            last = [f"{pad}    if ({name} == {at(hi, 1)}) break;"]
    elif form == 3:
        head = f"for ({name} = {at(hi)}; {name} > {at(lo)}; {name}{'--' if st == 1 else f' -= {st}'})"
        if st != 1:         # must not step below the bound
            pre = [f"{pad}if ({hi} >= {lo} && ({hi} - {lo}) % {st} == 0)"]
    elif form == 4 and signed:
        head = f"for ({name} = {at(hi)} - 1; {name} >= {at(lo)}; {name}--)"
    elif form == 5:
        pre = [f"{pad}{name} = {at(lo)};", f"{pad}if ({name} < {at(hi)})"]
        head = "do"
        post = [f"{pad}while (++{name} < {at(hi)});"]
    elif form == 6:
        pre = [f"{pad}{name} = {at(hi)};"]
        head = f"while ({name}-- > {at(lo)})"
    elif form == 7:
        pre = [f"{pad}{name} = {at(lo)};"]
        head = f"while ({name} < {at(hi)})"
        post = "inc"
    elif form == 8:         # two counters closing in
        other = "ijk"[d] + "2"
        f.decls[other] = "s32"
        head = f"for ({name} = {at(lo)}, {other} = (s32){hi}; (s32){name} < {other}; {name}++, {other}--)"
        others = [(other, d)]
    elif form == 9:         # a secondary induction variable with its own step
        other = "ijk"[d] + "2"
        f.decls[other] = "s32"
        pre = [f"{pad}{other} = {R.randrange(0, 8)};"]
        head = f"for ({name} = {at(lo)}; {name} < {at(hi)}; {name}++)"
        post = "sec"
    elif form == 11:        # no test before the first round: runs once even when the range is empty
        pre = [f"{pad}{name} = {at(lo)};"]
        head = "do"
        post = [f"{pad}while (++{name} < {at(hi)});"]
    elif form == 12 and signed:
        pre = [f"{pad}{name} = {at(hi)};"]
        head = "do"
        post = [f"{pad}while (--{name} > {at(lo)});"]
    else:
        head = f"for ({name} = {at(lo)}; {name} < {at(hi)}; {name}++)"
    f.ivars.append((var, d))
    f.ivars += others
    f.depth += 1
    body = []
    for _ in range(R.randrange(1, 4)):
        body += stmt(f, pad + "    ", budget)
    f.depth -= 1
    f.ivars = [x for x in f.ivars if x[1] != d]
    tail = []
    if post == "inc" or post == "sec" or last or head == "do":
        # 'continue' would skip the increment (or the break, or reach a test that expects a round done)
        body = [b.replace("continue;", "break;") for b in body]
    if post == "inc":
        body.append(f"{pad}    {name}++;")
    elif post == "sec":
        o = "ijk"[d] + "2"
        body.insert(0, f"{pad}    s += (u32)A32[{o} & 63];" if R.random() < 0.5 else f"{pad}    B32[{o} & 63] = (s32)s;")
        body.append(f"{pad}    {o} += {R.choice([1, 2, 3, 5])};")
    elif post:
        tail = post
    return pre + [f"{pad}{head} {{"] + body + last + [pad + "}"] + tail


def wrap_loop(f, pad):
    """A narrow counter that really wraps, indexing a table of 256; leaves by break or by meeting its end."""
    k = R.randrange(7)
    stop = R.choice([1, 2, 7, 100, 255, 256, 257, 300, 600])
    use = R.choice(["s = s * 3u + (u32)W32[{c}] + W8[{c}];", "W32[{c}] = (s32)((u32)W32[{c}] + s); s += W8[{c}];",
                    "W8[{c}] = (u8)(W8[{d}] + s); s ^= (u32)W32[{d}];", "s += (u32)W32[{c}] * (u32){raw};"])
    if k == 0:
        fr = R.randrange(256)
        c, head = "wc", f"for (wc = {fr}; wc <= 255; wc++)"
    elif k == 1:
        c, head = "wc", "for (wc = (u8)n; wc != (u8)(n - 1u); wc++)"
    elif k == 2:
        fr = R.randrange(-128, 128)
        c, head = "ws + 128", f"for (ws = {fr}; ws >= -128; ws++)"
    elif k == 3:
        fr = R.randrange(256)
        c, head = "wc", f"for (wc = {fr}; wc >= 0; wc--)"
    elif k == 4:
        st = R.choice([3, 5, 7])
        c, head = "(wh & 255)", f"for (wh = (u16)(65500u + n); wh != (u16)(m * {st}u + 2u); wh += {st})"
        stop = 70000
    elif k == 5:
        c, head = "(u8)ws", f"for (ws = (s8)m; ws <= 127; ws += {R.choice([1, 2, 3])})"
    else:
        c, head = "(u8)(wc + m)", f"for (wc = (u8)(250u + n); wc < 250 || wc >= 250; wc++)"
    raw = ["wc", "wc", "ws", "wc", "wh", "ws", "wc"][k]
    body = use.format(c=c, d=f"(u8)({c} + {R.randrange(1, 255)})", raw=raw)
    return [f"{pad}wk = 0;", f"{pad}{head} {{ {body} if (++wk == {stop}u) break; }}"]


def ptr_loop(f, pad):
    """A pointer walking an array, up, down or to a sentinel."""
    base, t = R.choice([a for a in f.arrs if a[1] not in "PQ"])
    lo, hi = bound(f, 0, 64)
    k = R.randrange(4)
    if hi == "m" and lo.isdigit() and lo != "0" and k in (1, 2):
        lo = "0"
    use = R.choice([f"s = s * 33u + (u32)*p_{t};", f"*p_{t} = ({t})(s + (u32)*p_{t}); s += 7u;", f"s ^= (u32)*p_{t}; if (s & 16u) break;",
                    f"if ((u32)*p_{t} & 1u) continue; s += (u32)(p_{t} - {base});", f"p_{t}[1] = ({t})((u32)p_{t}[0] + s);"])
    if k == 0:
        return [f"{pad}for (p_{t} = {base} + {lo}; p_{t} < {base} + {hi}; p_{t}++) {{ {use} }}"]
    if k == 1:
        return [f"{pad}for (p_{t} = {base} + {hi}; p_{t} != {base} + {lo}; ) {{ --p_{t}; {use} }}"]
    if k == 2:
        return [f"{pad}e_{t} = {base} + {hi};", f"{pad}for (p_{t} = {base} + {lo}; p_{t} != e_{t}; ++p_{t}) {{ {use} }}"]
    return [f"{pad}for (pu = U8 + {lo}; pu < U8 + 64 && *pu; pu++) {{ s = s * 131u + *pu; if (s % 19u == 0) break; }}"]


protos = []
nf = R.randrange(4, 7 + SIZE)
for fk in range(nf):
    f = Fn()
    body = []
    kinds = R.sample(list(ARRAYS.items()), R.randrange(2, 5))
    f.arrs = [(a, t) for t, a in kinds]
    if R.random() < 0.5:
        f.arrs.append(("B32", "s32"))
    if R.random() < 0.4:
        f.arrs.append((R.choice(["AP", "AQ"]), R.choice("P") if False else None))
        f.arrs[-1] = (f.arrs[-1][0], "P" if f.arrs[-1][0] == "AP" else "Q")
    params = R.random() < 0.7
    if params:
        f.arrs += [("pa", "s32"), ("pb", "s32")]
    local = R.random() < 0.5
    if local:
        f.arrs.append(("la", R.choice(["s32", "u8", "s16"])))
    lt = f.arrs[-1][1] if local else None
    budget = [2 + SIZE]
    for _ in range(R.randrange(1, 4)):
        r = R.random()
        if r < 0.15:
            body += ptr_loop(f, "    ")
        elif r < 0.27:
            body += wrap_loop(f, "    ")
        else:
            body += loop(f, "    ", budget)
            if R.random() < 0.3:
                body += stmt(f, "    ", budget)
    text = "\n".join(body)
    out.append(f"static u32 f{fk}(u32 n, u32 m, s32 *pa, s32 *pb)\n{{")
    out.append(f"    u32 s = {R.randrange(1, 99999)}u; s64 t = {R.randrange(100)};")
    for name in sorted(f.decls):
        out.append(f"    {f.decls[name]} {name} = 0;")
    if "wk" in text:
        out.append("    u8 wc = 0; s8 ws = 0; u16 wh = 0; u32 wk = 0; (void)wc; (void)ws; (void)wh;")
    for t in ARRAYS:
        if f"p_{t}" in text:
            out.append(f"    {t} *p_{t}, *e_{t};")
    if "pu" in text:
        out.append("    u8 *pu;")
    if local:
        out.append(f"    {lt} la_[96]; {lt} *la = la_ + 16; int z;")
        out.append(f"    for (z = 0; z < 96; z++) la_[z] = ({lt})((u32)z * {R.randrange(3, 99999)}u + n);")
    clamp = R.randrange(3)
    out.append(["    n %= 65u; m %= 65u; if (n > m) { u32 x = n; n = m; m = x; }",
                "    if (n > 64u) n = 64u; if (m > 64u) m = 64u; if (m < n) m = n;",
                "    n &= 31u; m = n + (m & 31u);"][clamp])
    out.extend(body)
    if local:
        out.append("    for (z = 0; z < 96; z++) mix(la_[z]);")
    out.append("    (void)pa; (void)pb; (void)t;")
    out.append("    return s ^ (u32)t ^ (u32)(t >> 32);\n}\n")
out.append("int main(void)\n{\n    static const u32 ns[] = {0, 1, 2, 5, 31, 63, 64, 65, 100, 7};\n    u32 r, a, b;")
out.append("    for (r = 0; r < 12; r++) {\n        fill(r + vz);\n        a = ns[r % 10] + vz; b = ns[(r * 7 + 3) % 10] + vz;")
PAIRS = ["A32, B32", "A32, A32", "A32 + 1, A32", "A32, A32 + 1", "B32, B32 - 4", "B32 + 3, A32", "A32 - 8, A32 + 7"]
for fk in range(nf):
    out.append(f"        mix(f{fk}(a, b, {R.choice(PAIRS)})); mix(f{fk}(b, a + r, {R.choice(PAIRS)}));")
out.append('        sum();\n        printf("%u %u\\n", r, crc);\n    }\n    return 0;\n}')
print("\n".join(out))
