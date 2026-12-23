#!/usr/bin/env python3
"""What the language says an expression means, without a cast to say it: integer
promotions (bit-fields of every width too), the usual arithmetic conversions between
every pair of arithmetic types, the type of ?: and of an assignment, compound assignment
and ++/-- on narrow, _Bool, floating and bit-field objects, conversion of arguments and
of returned values, the type of integer constants, case labels against a controlling
expression of every type, pointer arithmetic with indices of every type.
usage: gensem.py SEED [SIZE] > prog.c

Each item is one line that declares its own operands (some volatile: computed by the
generated code; some not: folded by the compiler) and prints the size of the expression,
whether its promoted type is signed, its value and the object it changed.

No undefined behaviour, by trial: the generator compiles its candidate items with the
host gcc under UBSan and drops every line the compiler refuses or the sanitizer reports
(overflow, shifts, division, conversions out of range), until a run is clean. Two side
effects on one object never occur in one expression (at most one side effect in each).
Nothing depends on the data model: no long, no plain char, no size or difference of
pointers that is not converted to int, NaNs printed as one value."""
import os
import random
import re
import subprocess
import sys
import tempfile

seed = int(sys.argv[1])
SIZE = int(sys.argv[2]) if len(sys.argv) > 2 else 3
R = random.Random(seed * 7919 + 13)

HEAD = r"""#include <stdio.h>
#include <string.h>
typedef signed char sc; typedef unsigned char uc; typedef unsigned short us; typedef unsigned int ui;
typedef long long ll; typedef unsigned long long ull;
enum ea { A0, A1, A9 = 9, AK = 70000 };
enum eb { BM = -2, B0, B1, B5 = 5 };
struct bf { int a : 3; unsigned b : 3; int c : 31; unsigned d : 31; unsigned e : 32; int f : 32; ll g : 20; ull h : 20;
            _Bool l : 1; sc m : 5; uc n : 7; short o : 13; us p : 16; int s : 1; unsigned t : 1; enum ea u : 4; enum eb w : 4;
            ll i : 40; ull j : 40; ull k : 33; ll q : 64; ull r : 63; };
struct s3 { uc c[3]; };
struct s12 { int x; short y; ll z; };
static void show(int k, unsigned size, int sgn, ll v)
{
    printf("%d: %u %d %08x%08x\n", k, size, sgn, (unsigned)((ull)v >> 32), (unsigned)v);
}
static void showf(int k, unsigned size, double d)
{
    ull b;
    memcpy(&b, &d, 8);
    if (d != d) b = 0x7ff8000000000000ull;
    printf("%d: %u f %08x%08x\n", k, size, (unsigned)(b >> 32), (unsigned)b);
}
#define SI(k, e) show(k, (unsigned)sizeof(e), (int)((1 ? -1 : (e)) < 0), (ll)(e))
#define SB(k, e) show(k, (unsigned)sizeof(+(e)), (int)((1 ? -1 : (e)) < 0), (ll)(e))
#define SF(k, e) showf(k, (unsigned)sizeof(e), (double)(e))
#define PI(k, v) show(k, 0, 2, (ll)(v))
#define PF(k, v) showf(k, 0, (double)(v))
#ifdef TRIAL    /* the generator's trial run on the host: a division that traps there must not end it */
#include <setjmp.h>
#include <signal.h>
static sigjmp_buf jb_;
static void fpe_(int n) { (void)n; siglongjmp(jb_, 1); }
#define TRY if (!sigsetjmp(jb_, 1))
#define TRIAL_START signal(SIGFPE, fpe_);
#else
#define TRY
#define TRIAL_START
#endif
"""

INT = {
    "sc": ["-128", "-1", "0", "1", "5", "127", "-7"],
    "uc": ["0", "1", "128", "200", "255", "3"],
    "short": ["-32768", "-1", "1", "300", "32767", "-9"],
    "us": ["0", "1", "32768", "65535", "40000"],
    "int": ["(-2147483647 - 1)", "-1", "0", "1", "100000", "2147483647", "-13", "46341"],
    "ui": ["0u", "1u", "7u", "2147483648u", "4294967295u", "65536u"],
    "ll": ["-1ll", "0ll", "1ll", "0x100000000ll", "0x7fffffffffffffffll", "-0x80000000ll", "(-0x7fffffffffffffffll - 1)", "3000000000ll"],
    "ull": ["0ull", "1ull", "0xffffffffffffffffull", "0x8000000000000000ull", "0x100000000ull", "10ull"],
    "_Bool": ["0", "1"],
    "enum ea": ["A0", "A1", "A9", "AK"],
    "enum eb": ["BM", "B0", "B1", "B5"],
}
FLT = {
    "float": ["0.5f", "-1.5f", "3.0f", "1e10f", "16777217.0f", "0.1f", "-0.0f", "100.0f"],
    "double": ["0.1", "-2.5", "1e300", "4294967296.0", "2147483648.0", "-0.0", "7.0", "-2147483649.0", "0.99999999999999989"],
}
BF = {  # member: values that fit
    "a": ["-4", "-1", "0", "3"], "b": ["0", "1", "7"], "c": ["-1", "1073741823", "-1073741824", "5"],
    "d": ["0", "2147483647u", "9"], "e": ["0", "4294967295u", "2147483648u", "6"], "f": ["-1", "2147483647", "(-2147483647 - 1)"],
    "g": ["-1", "524287", "-524288"], "h": ["0", "1048575", "77"], "l": ["0", "1"], "m": ["-16", "15", "-1"], "n": ["0", "127"],
    "o": ["-4096", "4095", "-1"], "p": ["0", "65535"], "s": ["0", "-1"], "t": ["0", "1"], "u": ["A1", "A9"], "w": ["BM", "B5"],
    "i": ["-1", "549755813887ll", "-549755813888ll", "3"], "j": ["0", "1099511627775ull", "5"],
    "k": ["0", "8589934591ull", "4294967296ull"], "q": ["-1", "0x7fffffffffffffffll"], "r": ["0", "0x7fffffffffffffffull", "12"],
}
WIDE_BF = "ijkqr"
INT_LITS = ["0", "1", "-1", "2", "3", "7", "31", "32", "255", "256", "65535", "0x7fffffff", "0x80000000", "0xffffffff", "1u", "0u",
            "2147483648", "4294967296", "-2147483648", "1ll", "-1ll", "1ull", "0xffffffffffffffff", "037777777777", "040000000000",
            "'a'", "'\\0'", "A9", "BM", "AK", "0x8000000000000000", "9223372036854775807", "4294967295u", "100"]
FLT_LITS = ["1.0", "1.0f", "0.5", ".25f", "0x1p3", "1e10", "3.f", "-0.0", "2147483648.0", "1e-3f"]

serial = 0


class Item:
    """Operands of one item; expressions are built over them."""

    def __init__(self):
        self.decl = []
        self.ints = []      # (text, is bit-field)
        self.flts = []
        self.bfs = []
        n = 0
        for _ in range(R.randrange(2, 5)):
            t = R.choice(list(INT) + list(INT) + list(FLT))
            vol = "volatile " if R.random() < 0.5 else ""
            if t in INT:
                self.decl.append(f"{vol}{t} v{n} = {R.choice(INT[t])};")
                self.ints.append((f"v{n}", False))
            else:
                self.decl.append(f"{vol}{t} v{n} = {R.choice(FLT[t])};")
                self.flts.append(f"v{n}")
            n += 1
        if R.random() < 0.6:
            vol = "volatile " if R.random() < 0.4 else ""
            self.decl.append(f"{vol}struct bf s;")
            self.decl.append("memset((void *)&s, 0, sizeof s);")
            pool = [m for m in BF if m not in WIDE_BF or R.random() < 0.5]
            for m in R.sample(pool, R.randrange(1, 4)):
                self.decl.append(f"s.{m} = {R.choice(BF[m])};")
                self.ints.append((f"s.{m}", True))
        if not self.ints:
            self.decl.append("int v9 = 3;")
            self.ints.append(("v9", False))
        # the one object the expression may change: chosen now, so that no other operand names it
        self.target = None
        self.busy = None
        if R.random() < 0.45:
            cands = [(n, "i", bf) for n, bf in self.ints] + [(n, "f", False) for n in self.flts]
            self.victim = R.choice(cands)
            self.busy = self.victim[0]
            self.flts = [x for x in self.flts if x != self.busy]
        else:
            self.victim = None

    def leaf(self, cat):
        """cat 'i': an integer operand; 'f': a floating one; 'a': either. Returns (text, category, is bit-field)."""
        r = R.random()
        if cat == "a":
            cat = "f" if self.flts and R.random() < 0.3 else "i"
        if cat == "f":
            if self.flts and r < 0.8:
                return R.choice(self.flts), "f", False
            return R.choice(FLT_LITS), "f", False
        free = [x for x in self.ints if x[0] != self.busy]
        if free and r < 0.8:
            name, bf = R.choice(free)
            return name, "i", bf
        return R.choice(INT_LITS), "i", False

    def effect(self, d):
        """A side effect on one object that appears nowhere else in the expression."""
        name, cat, bf = self.victim
        self.target = (name, cat)
        r = R.random()
        if r < 0.3:
            text = R.choice([f"{name}++", f"++{name}", f"{name}--", f"--{name}"])
        elif r < 0.55:
            text = f"({name} = {self.expr('a', d + 1, False)[0]})"
        else:
            if cat == "f":
                op = R.choice(["+=", "-=", "*=", "/="])
                text = f"({name} {op} {self.expr('a', d + 1, False)[0]})"
            else:
                op = R.choice(["+=", "-=", "*=", "/=", "%=", "<<=", ">>=", "&=", "|=", "^="])
                want = "a" if op in ("+=", "-=", "*=", "/=") else "i"
                rhs = self.expr(want, d + 1, False)[0]
                if op in ("<<=", ">>="):
                    rhs = f"({rhs} & {R.choice([3, 7, 15, 31])})"
                elif op in ("/=", "%=") and want == "i" and R.random() < 0.7:
                    rhs = f"({rhs} | 1)"
                text = f"({name} {op} {rhs})"
        # the value of ++x, x = e and x op= e has the type of x: for a bit-field, not something sizeof takes
        return text, cat, bf

    def expr(self, cat, d=0, se=True):
        """cat as in leaf(). Returns (text, category, is bit-field)."""
        r = R.random()
        if se and self.victim and self.target is None and r < 0.25:
            t = self.effect(d)
            if cat == "i" and t[1] == "f":
                return f"(int)({t[0]} != 0)", "i", False
            return t
        if d > 2 or r < 0.22:
            return self.leaf(cat)
        k = R.random()
        left = se and R.random() < 0.5
        if cat != "i" and k < 0.30:                             # arithmetic on anything
            a, b = self.expr("a", d + 1, se and left), self.expr("a", d + 1, se and not left)
            op = R.choice(["+", "-", "*", "/", "+", "-"])
            return f"({a[0]} {op} {b[0]})", ("f" if "f" in (a[1], b[1]) else "i"), False
        if k < 0.45:
            a, b = self.expr("i", d + 1, se and left), self.expr("i", d + 1, se and not left)
            op = R.choice(["+", "-", "*", "/", "%", "&", "|", "^", "+", "-"])
            if op in "/%" and R.random() < 0.7:         # fewer rounds of pruning: a division by zero ends the trial run
                return f"({a[0]} {op} ({b[0]} | 1))", "i", False
            return f"({a[0]} {op} {b[0]})", "i", False
        if k < 0.55:
            a, b = self.expr("i", d + 1, se and left), self.expr("i", d + 1, se and not left)
            return f"({a[0]} {R.choice(['<<', '>>'])} ({b[0]} & {R.choice([1, 7, 15, 31, 63])}))", "i", False
        if k < 0.67:
            a, b = self.expr("a", d + 1, se and left), self.expr("a", d + 1, se and not left)
            return f"({a[0]} {R.choice(['<', '<=', '>', '>=', '==', '!='])} {b[0]})", "i", False
        if k < 0.73:
            a, b = self.expr("a", d + 1, se and left), self.expr("a", d + 1, se and not left)
            return f"({a[0]} {R.choice(['&&', '||'])} {b[0]})", "i", False
        if k < 0.80:
            a = self.expr("i" if cat == "i" else "a", d + 1, se)
            op = R.choice(["-", "+", "~", "!"]) if a[1] == "i" else R.choice(["-", "+", "!"])
            return f"({op}{a[0]})", ("i" if op == "!" else a[1]), False
        if k < 0.90:
            c = self.expr("a", d + 1, False)
            want = "i" if cat == "i" else "a"
            a, b = self.expr(want, d + 1, se and left), self.expr(want, d + 1, se and not left)
            return f"({c[0]} ? {a[0]} : {b[0]})", ("f" if "f" in (a[1], b[1]) else "i"), False
        if k < 0.95:
            t = R.choice(list(INT) if cat == "i" else list(INT) + list(FLT))
            a = self.expr("a" if t in FLT or R.random() < 0.3 else "i", d + 1, se)
            return f"(({t}){a[0]})", ("f" if t in FLT else "i"), False
        if k < 0.98:
            a, b = self.expr("a", d + 1, False), self.expr(cat, d + 1, se)
            return f"({a[0]}, {b[0]})", b[1], b[2]
        a = self.expr("a", d + 1, False)
        if a[2]:
            return f"((int)sizeof(+{a[0]}))", "i", False
        return f"((int)sizeof({a[0]}))", "i", False


def show(k, e):
    text, cat, bf = e
    return f"SF({k}, {text});" if cat == "f" else f"SB({k}, {text});" if bf else f"SI({k}, {text});"


def expression():
    it = Item()
    k = serial
    e = it.expr("a")
    out = " ".join(it.decl) + " " + show(k, e)
    if it.target:
        out += f" P{'F' if it.target[1] == 'f' else 'I'}({k}, {it.target[0]});"
    return out


def literal():
    lit = R.choice(INT_LITS + FLT_LITS)
    cat = "f" if lit in FLT_LITS else "i"
    r = R.random()
    if r < 0.3:
        text = lit
    elif r < 0.5:
        text = f"({R.choice(['-', '+'])}{lit})"
    elif r < 0.6 and cat == "i":
        text = f"(~{lit})"
    elif r < 0.8:
        other = R.choice(INT_LITS)
        text = f"({lit} {R.choice(['+', '-', '<', '==', '/'])} {other})"
        if text.split()[1] in ("<", "=="):
            cat = "i"
    elif cat == "i":
        text = f"({lit} >> {R.choice([1, 4, 31])})"
    else:
        text = f"({lit} * {R.choice(FLT_LITS)})"
    return show(serial, (text, cat, False))


def conversion():
    """Arguments converted as if by assignment; returned values converted to the function's type."""
    it = Item()
    t = R.choice(list(INT) + list(FLT))
    name = t.replace(" ", "_")
    e = it.expr("a" if R.random() < 0.5 else "i", 1, False)
    if R.random() < 0.5:
        call = f"cv_{name}({e[0]})"
    else:
        via = R.choice(["ll", "ull", "int", "ui"]) if e[1] == "i" else "double"
        if t not in FLT and via == "double":
            call = f"cv_{name}({e[0]})"
        else:
            call = f"rt_{name}_{via}({e[0]})"
    return " ".join(it.decl) + " " + show(serial, (call, "f" if t in FLT else "i", False))


CASES = ["-1", "0", "1", "2", "127", "128", "255", "256", "-128", "65535", "65536", "0x7fffffff", "(-0x7fffffff - 1)", "0xffffffffu",
         "0x100000000ll", "0x1000000ffll", "-0x100000000ll", "A9", "BM", "7", "-2", "3", "'a'", "0x80000001u", "0xffffffffffffffffull"]


def value_of(c):
    c = {"A9": "9", "BM": "-2", "'a'": "97"}.get(c, c)
    return eval(c.replace("ull", "").replace("ll", "").replace("u", ""))


def switch():
    it = Item()
    it.victim = it.busy = None
    name, bf = R.choice(it.ints)
    wide = False
    decl = " ".join(it.decl)
    m = re.search(r"(ll|ull) " + re.escape(name) + r" =", decl)
    if m or (bf and name[2] in WIDE_BF):
        wide = True
    if bf and name[2] in WIDE_BF:       # the type of a bit-field wider than int is not one a case label is sure of
        sel = f"(ll){name}"
    else:
        sel = R.choice([name, name, f"({name} + 0)", f"(sc){name}", f"(uc){name}", f"(us){name}", f"-{name}", f"~{name}"])
        if sel.startswith("(sc)") or sel.startswith("(uc)") or sel.startswith("(us)"):
            wide = False
    seen, labels = set(), []
    for c in R.sample(CASES, R.randrange(2, 9)):
        v = value_of(c) % (1 << 64 if wide else 1 << 32)
        if v not in seen:
            seen.add(v)
            labels.append(c)
    body = " ".join(f"case {c}: r_ = {n + 1}; {R.choice(['break;', 'break;', 'break;', ''])}" for n, c in enumerate(labels))
    dflt = R.choice(["default: r_ = 99; break;", "default: r_ += 50;", ""])
    return f"{decl} int r_ = 0; switch ({sel}) {{ {body} {dflt} }} show({serial}, 0, 3, r_);"


def pointers():
    it = Item()
    name, bf = R.choice(it.ints)
    decl = " ".join(it.decl)
    idx = f"({name} & 3)" if R.random() < 0.6 else f"((int){name} % 3)"       # -2 .. 3
    pre = ("int a_[12]; struct s3 t_[8]; struct s12 w_[6]; short m_[4][5]; int *p_ = a_ + 6, *q_ = a_ + 9; int i_; "
           "for (i_ = 0; i_ < 12; i_++) a_[i_] = i_ * 7 + 1; memset(t_, 0, sizeof t_); memset(w_, 0, sizeof w_); "
           "for (i_ = 0; i_ < 20; i_++) m_[i_ / 5][i_ % 5] = (short)(i_ * 3); ")
    i, j = R.randrange(8), R.randrange(8)
    forms = [
        f"p_[{idx}]", f"*(p_ + {idx})", f"{idx}[p_]", f"*(p_ - {idx})", f"*({idx} + p_)", f"(int)(&t_[{i}] - &t_[{j}])",
        f"(int)(&w_[{i % 6}] - &w_[{j % 6}])", f"(int)((uc *)&w_[{i % 6}] - (uc *)&w_[{j % 6}])", f"(int)((p_ + {idx}) - q_)",
        f"(p_ + {idx} < q_)", f"(p_ + {idx} == a_ + 6)", f"(int)(&m_[{i % 4}][{j % 5}] - &m_[{i % 4}][0])", f"(int)(&m_[{i % 4}] - &m_[{j % 4}])",
        f"(*(m_ + {i % 4}))[{j % 5}]", f"*(*(m_ + {i % 4}) + {j % 5})", f"(int)(sizeof m_ / sizeof m_[0])", f"(int)sizeof *m_",
        f"(int)sizeof(m_[0][0] + {name})", f"((p_ += {idx}), *p_)", f"(*p_++ + *q_)", f"(*--q_ - p_[{idx}])", f"(int)(q_ - p_)",
        f"(({name} ? p_ : q_) == p_)", f"(({name} ? p_ : 0) == 0)", f"(!p_ + (p_ && {name}))", f"((void *)p_ == (void *)(a_ + 6))",
        f"(int)((uc *)(p_ + 1) - (uc *)p_)", f"(int)(&(&t_[{i}])->c[2] - &t_[0].c[0])", f"(int)(&w_[{i % 6}].z - (ll *)w_)",
        f"\"semantics\"[{idx} + 2]", f"(int)sizeof(\"ab\" \"cd\")", f"*(\"0123456789\" + {idx} + 4)",
    ]
    if bf and name[2] in WIDE_BF:
        forms = forms[5:8] + forms[11:17]
    return f"{decl} {pre}show({serial}, 0, 4, (ll){R.choice(forms)});"


def helpers():
    out = []
    for t in list(INT) + list(FLT):
        name = t.replace(" ", "_")
        out.append(f"static {t} cv_{name}({t} x) {{ return x; }}")
        for via in ["ll", "ull", "int", "ui"] + (["double"] if t in FLT else []):
            out.append(f"static {t} rt_{name}_{via}({via} x) {{ return x; }}")
    return out


items = []
for kind, n in ((expression, 40 * SIZE), (literal, 5 * SIZE), (conversion, 6 * SIZE), (switch, 5 * SIZE), (pointers, 5 * SIZE)):
    for _ in range(n):
        serial += 1
        items.append("    TRY { " + kind() + " }")
R.shuffle(items)


def program(lines):
    return HEAD + "\n".join(helpers()) + "\nint main(void)\n{\n    TRIAL_START\n" + "\n".join(lines) + "\n    return 0;\n}\n"


def transcript(src, exe, options):
    """What the program prints when built with these options, by item."""
    cc = subprocess.run(["gcc", "-std=gnu99", "-w", *options, "-o", exe, src], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if cc.returncode:
        sys.exit("gensem: host compiler: " + cc.stdout.decode(errors="replace")[:2000])
    run = subprocess.run([exe], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60)
    by = {}
    for line in run.stdout.decode().splitlines():
        by.setdefault(line.split(":")[0], []).append(line)
    return by


def prune(lines):
    """Drop the lines the host compiler refuses or its sanitizer reports, then those whose
    result depends on how the host compiler was run: it folds some expressions before it
    instruments them ('-(x + x) != 0' becomes 'x != -x'), so the sanitizer does not see
    every overflow."""
    first = (HEAD + "\n".join(helpers()) + "\nint main(void)\n{\n    TRIAL_START\n").count("\n") + 1     # line of the first item
    with tempfile.TemporaryDirectory() as d:
        src, exe = os.path.join(d, "p.c"), os.path.join(d, "p")
        for rounds in range(60):
            with open(src, "w") as f:
                f.write(program(lines))
            cc = subprocess.run(["gcc", "-std=gnu99", "-w", "-DTRIAL", "-fsanitize=undefined,float-cast-overflow", "-o", exe, src],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            if cc.returncode:
                bad = {int(m) for m in re.findall(r"p\.c:(\d+):\d+: error", cc.stdout.decode(errors="replace"))}
                if not bad:
                    sys.exit("gensem: the host compiler fails without naming a line:\n" + cc.stdout.decode(errors="replace")[:2000])
            else:
                env = dict(os.environ, UBSAN_OPTIONS="halt_on_error=0:print_stacktrace=0")
                run = subprocess.run([exe], stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env, timeout=60)
                bad = {int(m) for m in re.findall(r"p\.c:(\d+):\d+: runtime error", run.stderr.decode(errors="replace"))}
                if not bad:
                    if run.returncode:
                        sys.exit("gensem: the host run fails without a report: status %d" % run.returncode)
                    break
            lines = [l for n, l in enumerate(lines) if n + first not in bad]
        else:
            sys.exit("gensem: no clean program after 60 rounds")
        a = transcript(src, exe, ["-O0", "-fwrapv"])
        b = transcript(src, exe, ["-O2"])
        keep = []
        for l in lines:
            k = re.search(r"\((\d+), ", l).group(1)
            if a.get(k) == b.get(k):
                keep.append(l)
        if os.environ.get("GENSEM_DEBUG"):
            sys.stderr.write(f"gensem: {rounds + 1} rounds, {len(lines) - len(keep)} items depend on the host's options\n")
        return keep


sys.stdout.write(program(prune(items)))
