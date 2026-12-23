#!/usr/bin/env python3
"""Differential tests of ncpp against gcc -E, plus behaviour tests and a fuzzer.

Both outputs are tokenised here (independently of ncpp's lexer); the token
spellings and the file:line that the line markers assign to each token must
agree. In assembler mode the presence of white space between tokens of a line
must agree too."""
import argparse
import glob
import os
import random
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
TARGET_DEFINES = ["-D__riscv=1", "-D__riscv_xlen=32", "-D__ILP32__=1", "-D__n2d__=1",
                  "-D__CHAR_UNSIGNED__=1"]
ENV = dict(os.environ, SOURCE_DATE_EPOCH="0", LC_ALL="C")
TIMEOUT = 30
# what glibc's headers need to know about the machine they describe
HOST_DEFINES = ["-U__ILP32__", "-D__x86_64__=1", "-D__LP64__=1"]

MARKER = re.compile(r'^# (\d+) "((?:\\.|[^"\\])*)"((?: \d)*)$')
TOKEN = re.compile(r'''
    (?P<ws>[ \t\r\f\v]+)
  | (?P<str>L?"(?:\\.|[^"\\\n])*")
  | (?P<chr>L?'(?:\\.|[^'\\\n])+')
  | (?P<num>\.?[0-9](?:[eEpP][+-]|[0-9A-Za-z_.$\x80-\U0010ffff])*)
  | (?P<id>[A-Za-z_$\x80-\U0010ffff][0-9A-Za-z_$\x80-\U0010ffff]*)
  | (?P<bad>["'].*)
  | (?P<punct>%:%:|\.\.\.|<<=|>>=|->|\+\+|--|<<|>>|<=|>=|==|!=|&&|\|\||\*=|/=|%=|\+=|-=|&=
      |\^=|\|=|\#\#|<:|:>|<%|%>|%:|.)
''', re.X)


def tokenize(text):
    """[(spelling, file, line, space_before)]"""
    out = []
    name, line = "?", 1
    for raw in text.split("\n"):
        m = MARKER.match(raw)
        if m:
            line, name = int(m.group(1)), m.group(2)
            continue
        space = None  # first token of a line: indentation is irrelevant
        for t in TOKEN.finditer(raw):
            if t.lastgroup == "ws":
                if space is not None:
                    space = True
                continue
            out.append((t.group(), name, line, bool(space)))
            space = False
        line += 1
    return out


def run(cmd, cwd):
    try:
        p = subprocess.run(cmd, cwd=cwd, env=ENV, capture_output=True, timeout=TIMEOUT)
    except subprocess.TimeoutExpired:
        return 124, "", "timeout"
    return (p.returncode, p.stdout.decode("utf-8", "surrogateescape"),
            p.stderr.decode("utf-8", "replace"))


class Suite:
    def __init__(self, ncpp):
        self.ncpp = ncpp
        self.count = {}
        self.failures = []
        self.rejected = {}  # tests both preprocessors refused

    def record(self, group, name, problem):
        self.count[group] = self.count.get(group, 0) + 1
        if problem:
            self.failures.append((group, name, problem))

    def diff(self, group, path, flags, cwd, name=None):
        """One differential test of the file `path` (relative to cwd)."""
        asm = path.endswith(".S")
        gcc = ["gcc", "-E", "-undef", "-nostdinc", "-funsigned-char"] + TARGET_DEFINES
        gcc += ["-x", "assembler-with-cpp"] if asm else ["-std=c99"]
        gc, gout, gerr = run(gcc + flags + [path], cwd)
        nc, nout, nerr = run([self.ncpp, "-nostdinc"] + flags + [path], cwd)
        if gc and nc:
            self.rejected[group] = self.rejected.get(group, 0) + 1
        # Random assembler programs ignore GCC's extra spaces at expansion
        # boundaries where nothing could paste; written files compare strictly.
        self.record(group, name or path, compare(asm, gc, gout, gerr, nc, nout, nerr,
                                                 group == "random-asm",
                                                 # GCC gives all of a spliced line one number
                                                 group != "random-space"))


def gcc_only_padding(prev, cur):
    """Spaces GCC adds at expansion boundaries although nothing would paste.
    ncpp does not add them (in assembler they are at best harmless)."""
    name = prev[0].isalpha() or prev[0] == "_"
    return ((prev[0] in ".0123456789" and prev != "." and cur[0] in "+-") or
            (prev == ":" and cur[0] in ":>") or prev == "\\" or
            (prev == "#" and cur[0] in "#%") or (name and cur[0] in "\"'") or
            (prev[-1] in "\"'" and (cur[0].isalpha() or cur[0] == "_")))


def separable(prev, cur):
    """Would the two spellings still be read as two tokens when adjacent?"""
    return [t.group() for t in TOKEN.finditer(prev + cur)] == [prev, cur]


def compare(asm, gc, gout, gerr, nc, nout, nerr, lenient=False, lines=True):
    if nc not in (0, 1):
        return "ncpp crashed or hung (status %d): %s" % (nc, nerr[-300:])
    if (gc != 0) != (nc != 0):
        return "exit status gcc=%d ncpp=%d\n  gcc: %s\n  ncpp: %s" % (gc, nc, gerr[:300],
                                                                      nerr[:300])
    if gc:
        return None
    a, b = tokenize(gout), tokenize(nout)
    if not lines:
        a, b = [t[:1] for t in a], [t[:1] for t in b]
    width = 4 if asm else 3
    for i, (x, y) in enumerate(zip(a, b)):
        if x[:width] != y[:width] and not (lines and x[:3] == y[:3] and x[3] and i
                                           and (gcc_only_padding(a[i - 1][0], x[0]) or
                                                lenient and separable(a[i - 1][0], x[0]))):
            ctx = " ".join(t[0] for t in a[max(0, i - 6):i])
            return "token %d after '%s': gcc %r, ncpp %r" % (i, ctx, x, y)
    if len(a) != len(b):
        i = min(len(a), len(b))
        rest = a[i:i + 5] if len(a) > i else b[i:i + 5]
        return "gcc has %d tokens, ncpp %d; first extra: %r" % (len(a), len(b), rest)
    return None


def flags_of(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        first = f.readline()
    m = re.match(r"\s*(?://|/\*)\s*flags:(.*?)(?:\*/)?\s*$", first)
    return m.group(1).split() if m else []


def directed(s):
    cases = os.path.join(HERE, "cases")
    for p in sorted(glob.glob(cases + "/*.[cS]")):
        name = os.path.basename(p)
        before = s.rejected.get("directed", 0)
        s.diff("directed", name, flags_of(p), cases, name)
        rejected = s.rejected.get("directed", 0) - before
        if rejected != name.startswith("err_"):
            s.failures.append(("directed", name, "a case named err_* must be rejected by "
                               "both, and no other case may be"))


def repo_files(s):
    r = subprocess.run(["git", "-C", ROOT, "ls-files", "*.c", "*.h", "*.S"],
                       capture_output=True, text=True, check=True)
    for rel in r.stdout.split():
        if rel.startswith("cc/cpp/tests/"):
            continue
        d = os.path.dirname(rel)
        flags = ["-Iinclude"] + (["-I" + d] if d else []) + host_header_flags() + HOST_DEFINES
        for extra in ("libc/include", "kernel/include", "kernel", "fs", "net"):
            if os.path.isdir(os.path.join(ROOT, extra)):
                flags.append("-I" + extra)
        s.diff("repo", rel, flags, ROOT)


def third_party_dirs():
    dirs = [os.path.join(ROOT, "third_party")]
    r = subprocess.run(["git", "-C", ROOT, "rev-parse", "--git-common-dir"],
                       capture_output=True, text=True)
    if r.returncode == 0:
        main = os.path.dirname(os.path.abspath(os.path.join(ROOT, r.stdout.strip())))
        dirs.append(os.path.join(main, "third_party"))
    return [d for d in dirs if os.path.isdir(d)]


def host_header_flags():
    """The host's C library headers: a large real-world macro workload."""
    gccinc = run(["gcc", "-print-file-name=include"], HERE)[1].strip()
    multi = run(["gcc", "-print-multiarch"], HERE)[1].strip()
    flags = []
    for d in ("/usr/include", os.path.join("/usr/include", multi), gccinc):
        if os.path.isdir(d):
            flags += ["-isystem", d]
    return flags


C99_HEADERS = """assert complex ctype errno fenv float inttypes iso646 limits locale math setjmp
signal stdarg stdbool stddef stdint stdio stdlib string tgmath time wchar wctype""".split()


def system_headers(s):
    """Each C99 header of the host, with a few uses of its macros."""
    flags = host_header_flags()
    body = ("int v[] = {INT_MAX, EOF, NULL, BUFSIZ};\n"
            "int64_t x = INT64_C(5) + SIZE_MAX; assert(x); printf(\"%\" PRId64, x);\n"
            "offsetof(struct s, m); errno = EINVAL; va_arg(ap, int); SIG_DFL; isnan(1.0);\n")
    with tempfile.TemporaryDirectory() as tmp:
        everything = "".join("#include <%s.h>\n" % h for h in C99_HEADERS)
        units = [(h, "#include <%s.h>\n" % h) for h in C99_HEADERS]
        units += [("all", everything + body), ("all-gnu", "#define _GNU_SOURCE 1\n" + everything + body),
                  ("posix", "#include <unistd.h>\n#include <fcntl.h>\n#include <sys/stat.h>\n"
                            "#include <sys/socket.h>\n#include <netinet/in.h>\nO_CREAT S_ISREG(m)\n"
                            "htons(1) STDIN_FILENO\n")]
        for name, text in units:
            with open(os.path.join(tmp, "h.c"), "w") as f:
                f.write(text)
            s.diff("sys-headers", "h.c", flags + HOST_DEFINES, tmp, name)


# Cases ncpp does not claim to handle, each with the reason.
EXCLUDED = {
    "950919-1.c": "GNU #assert syntax (#if x#cpu(m68k)), a removed extension",
    "pr110386-2.c": "host x86 headers: GCC's #pragma GCC target redefines __SSE__ and friends",
}


def external(s, quick):
    """c-testsuite, gcc.c-torture and gcc's own preprocessor tests."""
    dirs = third_party_dirs()
    if not dirs:
        print("note: third_party/ is absent; external corpus skipped")
        return
    seen = 0
    for base in dirs[:1]:
        for d, _, names in sorted(os.walk(base)):
            low = d.lower()
            if "c-testsuite" in low and low.endswith("single-exec"):
                group = "c-testsuite"
            elif "c-torture" in low:
                group = "c-torture"
            elif low.endswith("gcc.dg/cpp") or "/gcc.dg/cpp/" in low or "c-c++-common/cpp" in low:
                group = "gcc.dg/cpp"
            else:
                continue
            picked = sorted(n for n in names if n.endswith((".c", ".S")))
            if quick:
                picked = picked[::25]
            headers = host_header_flags() + HOST_DEFINES
            for n in picked:
                seen += 1
                if n in EXCLUDED:
                    print("excluded: %s: %s" % (n, EXCLUDED[n]))
                    continue
                s.diff(group, n, headers, d, os.path.join(d, n))
    if not seen:
        print("note: no external preprocessor/C corpus found under", dirs[0])


def behaviour(s):
    """Things gcc cannot judge: dependencies, reproducibility, diagnostics."""
    with tempfile.TemporaryDirectory() as tmp:
        def put(name, text):
            path = os.path.join(tmp, name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w") as f:
                f.write(text)

        def ncpp(args, env=None):
            p = subprocess.run([s.ncpp] + args, cwd=tmp, env=env or ENV, capture_output=True,
                               text=True, timeout=TIMEOUT)
            return p.returncode, p.stdout, p.stderr

        def check(name, ok, detail=""):
            s.record("behaviour", name, None if ok else "failed " + detail)

        put("inc/a.h", '#pragma once\n#include "b b.h"\nint a;\n')
        put("inc/b b.h", "int b;\n")
        put("sys/s.h", "int s;\n")
        put("m.c", '#include "a.h"\n#include <s.h>\n#include "a.h"\nint m;\n')
        base = ["-I", "inc", "-isystem", "sys"]
        rc, out, _ = ncpp(base + ["-M", "m.c"])
        check("-M", rc == 0 and out.replace("\\\n", "").split() ==
              ["m.o:", "m.c", "inc/a.h", "inc/b\\", "b.h", "sys/s.h"], out)
        rc, out, _ = ncpp(base + ["-MM", "-MT", "x", "m.c"])
        check("-MM", rc == 0 and "sys/s.h" not in out and out.startswith("x: m.c"), out)
        rc, out, err = ncpp(base + ["-MD", "-MF", "m.d", "-MP", "-o", "m.i", "m.c"])
        dep = open(os.path.join(tmp, "m.d")).read()
        check("-MD -MF -MP", rc == 0 and out == "" and dep.startswith("m.i:") and
              "\nsys/s.h:\n" in dep, dep + err)
        gout = subprocess.run(["gcc", "-E", "-undef", "-nostdinc"] + base + ["m.c"], cwd=tmp,
                              capture_output=True, text=True).stdout
        mine = open(os.path.join(tmp, "m.i")).read()
        flags3 = [l for l in mine.split("\n") if l.endswith(" 3")]
        check("system header marker flag", tokenize(mine) == tokenize(gout) and flags3, mine)
        rc, out, _ = ncpp(base + ["-P", "m.c"])
        check("-P", rc == 0 and out == "int b;\nint a;\nint s;\nint m;\n", repr(out))

        put("first/h.h/keep", "")
        put("second/h.h", "int found;\n")
        put("h.c", "#include <h.h>\n")
        rc, out, err = ncpp(["-P", "-I", "first", "-I", "second", "h.c"])
        check("directory in the search path", rc == 0 and out == "int found;\n", err)

        put("d.c", "__DATE__ __TIME__\n")
        for epoch, want in (("0", '"Jan  1 1970" "00:00:00"'),
                            ("951827696", '"Feb 29 2000" "12:34:56"'),
                            ("1798761599", '"Dec 31 2026" "23:59:59"'),
                            (None, '"Jan  1 1970" "00:00:00"')):
            env = dict(ENV)
            if epoch is None:
                del env["SOURCE_DATE_EPOCH"]
            else:
                env["SOURCE_DATE_EPOCH"] = epoch
            rc, out, _ = ncpp(["-P", "d.c"], env)
            check("date %s" % epoch, rc == 0 and out.strip() == want, out)
        rc, out, _ = ncpp(["-P", '-D__DATE__="d"', '-D__TIME__="t"', "d.c"])
        check("date override", rc == 0 and out.strip() == '"d" "t"', out)

        put("e.c", "int x;\n#error boom  here\n")
        rc, out, err = ncpp(["-o", "e.i", "e.c"])
        check("#error", rc == 1 and "e.c:2: error: #error boom here" in err and
              not os.path.exists(os.path.join(tmp, "e.i")), err)
        put("l.c", '#line 40 "other.c"\n#define f(x) x\nf(1,2)\n')
        rc, _, err = ncpp(["l.c"])
        check("diagnostic location", rc == 1 and "other.c:41: error:" in err, err)
        for name, text in (("self include", '#include "self.c"\n'), ("missing", '#include "no.h"\n'),
                           ("directory", '#include "inc"\n')):
            put("self.c", text)
            rc, _, err = ncpp(["self.c"])
            check(name, rc == 1 and "error" in err, "%d %s" % (rc, err))
        rc, _, err = ncpp(["does-not-exist.c"])
        check("no input", rc == 1, err)


PIECES = ["#", "##", "define", "include", "if", "ifdef", "ifndef", "elif", "else", "endif",
          "line", "pragma", "undef", "error", "defined", "__VA_ARGS__", "__LINE__", "__FILE__",
          "_Pragma", "f", "g", "x", "y", "(", "(", ")", ")", ",", ",", "...", "<", ">", '"', "'",
          "\\", "??/", "??=", "/*", "*/", "//", " ", " ", " ", "\n", "\n", "\n", "1", "0x",
          "18446744073709551616", "L'", "+", "-", "/", "%", "?", ":", "<<", "&&", "!", "%:",
          "\"a\"", "'b'", "\t", "\r", "\x00", "\xff", "."]

SKELETONS = ["#define f(x,...) ", "#define g(a,b) a##b #a ", "#define x f(x) g ", "#if ",
             "#include ", "#line ", "f(", "g(g(", "#define y y x "]


def soup(rng):
    parts = []
    for _ in range(rng.randrange(1, 200)):
        if rng.random() < 0.08:
            parts.append("\n" + rng.choice(SKELETONS))
        else:
            parts.append(rng.choice(PIECES))
            if rng.random() < 0.5:
                parts.append(" ")
    return "".join(parts)


def macro_program(rng):
    """A random but valid program built around macro replacement."""
    names = ["A", "B", "C", "F", "G", "H"]
    out, shape = [], {}

    def atom(params, variadic):
        pool = names + ["x", "1", "2.5e+", "+", "-", "<", "=", "(", ")", ",", ".", '"s\\n"', "'c'",
                        "__LINE__", "__FILE__"] + params * 4
        if variadic:
            pool += ["__VA_ARGS__"] * 3
        return rng.choice(pool)

    def expression(depth):
        parts = []
        for _ in range(rng.randrange(1, 4)):
            r = rng.random()
            name = rng.choice(names)
            if r < 0.45 and depth < 4:
                count = shape.get(name)
                count = rng.randrange(3) if count is None else count
                args = ", ".join(expression(depth + 1) if rng.random() < 0.85 else ""
                                 for _ in range(count))
                parts.append("%s(%s)" % (name, args))
            elif r < 0.7:
                parts.append(name)
            else:
                parts.append(rng.choice(["x", "1", "+", ")", "(", ",", "y"] if depth == 0 else
                                        ["x", "1", "+", "y"]))
        return (" " if rng.random() < 0.8 else "\n").join(parts)

    for _ in range(rng.randrange(3, 30)):
        r = rng.random()
        name = rng.choice(names)
        if r < 0.5:
            funclike = rng.random() < 0.7
            params = ["p", "q"][:rng.randrange(3)] if funclike else []
            variadic = funclike and rng.random() < 0.25
            body = []
            for i in range(rng.randrange(7)):
                t = atom(params, variadic)
                k = rng.random()
                if funclike and params and k < 0.12:
                    t = "#" + rng.choice(params + (["__VA_ARGS__"] if variadic else []))
                elif body and k < 0.22:
                    t = "## " + rng.choice(params + names + ["x", "1", "_"] +
                                           (["__VA_ARGS__"] if variadic else []))
                body.append(t)
            head = name
            if funclike:
                head += "(%s)" % ",".join(params + (["..."] if variadic else []))
                shape[name] = len(params) + (1 if variadic else 0)
            else:
                shape[name] = None
            out.append("#undef %s\n#define %s %s" % (name, head, " ".join(body)))
        else:
            out.append(expression(0))
    return "\n".join(out) + "\n"


def spacing_program(rng):
    """Macro programs aimed at what macro_program misses: every kind of white
    space, macros that vanish, stringified expansions (which make both spacing
    and painting visible), "##" chains, GNU comma pasting, unbalanced bodies
    and directives between the arguments."""
    gap = lambda: rng.choice(["", "", " ", " ", "  ", "\t", "/* c */", "\\\n", " \\\n "])
    wide = lambda: rng.choice([gap(), gap(), "\n", " \n ", "// c\n"])
    shape = {"E": None, "ID": 1, "STR": 1, "XSTR": 1, "CAT": 2, "XCAT": 2, "V": -1, "XV": -1}
    out = ["#define E", "#define ID(x) x", "#define STR(x) #x", "#define XSTR(x) STR(x)",
           "#define CAT(a,b) a##b", "#define XCAT(a,b) CAT(a,b)", "#define V(...) #__VA_ARGS__",
           "#define XV(...) V(__VA_ARGS__)"]
    user = ["A", "B", "C", "F", "G", "H", "AB", "FG"]
    plain = ["x", "y", "1", "+", "-", "[", "]", "=", "E", "E", "\"s\\n\"", "'\"'", "."]

    def call(depth):
        name = rng.choice(user + list(shape))
        n = shape.get(name, rng.choice([None, 1, 2]))
        if n is None:
            return name
        if rng.random() < 0.07:
            return name  # function-like name without its arguments
        count = rng.randrange(4) if n < 0 else n
        args = ",".join(wide() + argument(depth + 1) + wide() for _ in range(count))
        return name + (wide() if rng.random() < 0.2 else "") + "(" + args + ")"

    def argument(depth):
        parts = []
        for _ in range(rng.choice([0, 1, 1, 2, 3])):
            r = rng.random()
            if r < 0.5 and depth < 4:
                parts.append(call(depth))
            elif r < 0.6:
                parts.append("(" + rng.choice(["", ",", "x,y", "E"]) + ")")
            else:
                parts.append(rng.choice(plain + user))
        return "".join(p + gap() for p in parts)

    def define(name):
        kind = rng.choice(["object", "function", "function", "variadic", "named"])
        params = ["p", "q"][:rng.randrange(3)] if kind != "object" else []
        rest = {"variadic": "__VA_ARGS__", "named": "r"}.get(kind)
        usable = params + ([rest] if rest else [])
        body = []
        for _ in range(rng.randrange(6)):
            r = rng.random()
            if usable and r < 0.4:
                item = rng.choice(usable)
            elif usable and r < 0.5:
                item = "#" + gap() + rng.choice(usable)
            elif r < 0.7:
                item = rng.choice(user + ["E", "ID", "XSTR", "CAT"])
            elif r < 0.78:
                item = rng.choice(["(", ")", ",", "ID(", "XSTR("])
            else:
                item = rng.choice(plain)
            if body and rng.random() < 0.1:
                # mostly pastes that give a token; the others end the program
                body.append("##")
                if rng.random() < 0.8:
                    item = rng.choice(usable + user + ["x", "1"])
            body.append(item)
        if rest and rng.random() < 0.35:
            body += [",", "##", rest] + rng.choice([[], [], [], ["x"], ["x"], ["##", "x"]])
        if body and body[0] == "##":
            body = body[1:]
        text = "".join(b + gap() for b in body)
        head = name
        if kind != "object":
            tail = {"variadic": ["..."], "named": ["r..."]}.get(kind, [])
            head += "(%s)" % ",".join(params + tail)
            shape[name] = -1 if rest and not params else len(params) + (1 if rest else 0)
        else:
            shape[name] = None
        return "#undef %s\n#define %s %s" % (name, head, text)

    for _ in range(rng.randrange(4, 24)):
        r = rng.random()
        if r < 0.45:
            out.append(define(rng.choice(user)))
        elif r < 0.5:
            out.append("XSTR(%s\n#%s E\n%s\n#else\n%s\n#endif\n%s)" % (
                argument(2), rng.choice(["ifdef", "ifndef"]), argument(2), argument(2), argument(2)))
        else:
            out.append(rng.choice(["XSTR(%s)", "XV([%s])", "%s", "<%s>"]) % argument(0))
    return "\n".join(out) + "\n"


def random_programs(s, count, seed, generate=macro_program, file="r.c", group="random"):
    """Differential testing on random macro programs. Programs that either
    side rejects are only required to be rejected by both, except that GCC's
    handling of invalid pasting is not a hard error for us to copy."""
    rng = random.Random(seed)
    with tempfile.TemporaryDirectory() as tmp:
        for i in range(count):
            text = generate(rng)
            with open(os.path.join(tmp, file), "w") as f:
                f.write(text)
            before = len(s.failures)
            s.diff(group, file, [], tmp, "seed %d case %d" % (seed, i))
            if len(s.failures) > before:
                keep = os.path.join(tempfile.gettempdir(), "ncpp-%s-%d-%d%s" % (group, seed, i, file[1:]))
                with open(keep, "w") as f:
                    f.write(text)
                g, n, p = s.failures[-1]
                s.failures[-1] = (g, n, p + " (input saved as %s)" % keep)


def expression(rng, depth=0):
    if depth > 3 or rng.random() < 0.3:
        v = rng.choice([0, 1, 2, 3, 7, 31, 63, 64, 255, 2 ** 31, 2 ** 32 - 1, 2 ** 63 - 1,
                        2 ** 63, 2 ** 64 - 1, rng.randrange(2 ** 16)])
        r = rng.random()
        if r < 0.08:
            return rng.choice(["'a'", "'\\xff'", "'\\0'", "L'x'", "'ab'", "X", "defined Y",
                               "defined(Z)", "'\\377'", "L'\\x80000000'"])
        text = rng.choice(["%d", "0x%x", "0%o"]) % v
        return text + rng.choice(["", "", "u", "L", "LL", "ULL"])
    r = rng.random()
    if r < 0.12:
        return rng.choice("-+~!") + " " + expression(rng, depth + 1)
    if r < 0.2:
        return "(%s ? %s : %s)" % tuple(expression(rng, depth + 1) for _ in range(3))
    op = rng.choice("* / % + - << >> < > <= >= == != & ^ | && ||".split())
    right = expression(rng, depth + 1)
    if op in ("<<", ">>"):
        right = str(rng.randrange(64))
    a = expression(rng, depth + 1)
    if rng.random() < 0.5:
        return "(%s %s %s)" % (a, op, right)
    return "%s %s %s" % (a, op, right)


def random_expressions(s, count, seed):
    """Differential testing of #if arithmetic: 25 independent tests a file."""
    rng = random.Random(seed + 7919)
    with tempfile.TemporaryDirectory() as tmp:
        for i in range(count):
            text = "#define Z 1\n"
            done = 0
            while done < 25:
                e = expression(rng)
                probe = "#if %s\nyes\n#endif\n" % e
                with open(os.path.join(tmp, "p.c"), "w") as f:
                    f.write("#define Z 1\n" + probe)
                # keep only expressions gcc accepts (no division by zero)
                if run(["gcc", "-E", "-funsigned-char", "-std=c99", "p.c"], tmp)[0]:
                    continue
                done += 1
                # several views of the value: truth, sign, low and high bits
                for c in ("(%s)", "((%s) < 0)", "(((%s) & 1) != 0)", "((%s) * 0 - 1 > 0)",
                          "((%s) > 1000000)"):
                    text += "#if %s\nT\n#else\nF\n#endif\n" % (c % e)
            with open(os.path.join(tmp, "e.c"), "w") as f:
                f.write(text)
            before = len(s.failures)
            s.diff("expression", "e.c", [], tmp, "seed %d file %d" % (seed, i))
            if len(s.failures) > before:
                keep = os.path.join(tempfile.gettempdir(), "ncpp-expr-%d-%d.c" % (seed, i))
                with open(keep, "w") as f:
                    f.write(text)
                g, n, p = s.failures[-1]
                s.failures[-1] = (g, n, p + " (input saved as %s)" % keep)


ASM_WORDS = ["li a0, F(1)", "addi a0,a0,%lo(A)", "1: j 1b", "L##x:", "lw t0, G(2)(sp)",
             "x.y .L1", "# c A", "'a'", "a\\()", "\\name", "A-B", "-A", "<<A", "(A)", "A:B",
             ".word A,B", "F (x)", "%A", "$x", "1f+A", "@A", "#A"]


def asm_program(rng):
    out = []
    for _ in range(rng.randrange(3, 15)):
        n = rng.choice("ABCFGH")
        if rng.random() < 0.45:
            funclike = rng.random() < 0.5
            params = ["p", "q"][:rng.randrange(3)] if funclike else []
            pool = (ASM_WORDS + params * 6 + list("ABCFGH") +
                    ["-", "+", ".", "1", "x", "<", ":", "%", "lo", "(", ")", ","])
            body = [rng.choice(pool) for _ in range(rng.randrange(5))]
            if rng.random() < 0.2:
                # only pastes that give a token; the others are C errors
                words = ["L", "x", "1", "lo"] + list("ABCFGH") + params
                body[1:1] = [rng.choice(words), "##", rng.choice(words)]
            if funclike and params and rng.random() < 0.2:
                body.insert(0, "#" + params[0])
            head = "%s(%s)" % (n, ",".join(params)) if funclike else n
            out.append("#undef %s\n#define %s %s" % (n, head, " ".join(body)))
        else:
            words = [rng.choice(ASM_WORDS + [n + "()", n + "(1)", n + "(A,B)", n, n + n, "-", ".",
                                             "+"]) for _ in range(rng.randrange(1, 6))]
            out.append(rng.choice(["", "    ", "\t"]) + rng.choice([" ", ""]).join(words))
    return "\n".join(out) + "\n"


def fuzz(s, iterations, seconds, seed):
    rng = random.Random(seed)
    end = time.time() + seconds
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "f.c")
        asm = os.path.join(tmp, "f.S")
        for i in range(iterations):
            if time.time() > end:
                break
            text = soup(rng)
            if rng.random() < 0.03:
                text = "".join(chr(rng.randrange(256)) for _ in range(rng.randrange(500)))
            target = asm if i % 7 == 0 else path
            with open(target, "wb") as f:
                f.write(text.encode("latin-1"))
            try:
                p = subprocess.run([s.ncpp, "-I", tmp, "-o", os.path.join(tmp, "out"), target],
                                   cwd=tmp, env=ENV, capture_output=True, timeout=10)
                bad = None if p.returncode in (0, 1) else "status %d: %s" % (
                    p.returncode, p.stderr[-800:].decode("latin-1"))
            except subprocess.TimeoutExpired:
                bad = "hang"
            if bad:
                keep = os.path.join(tempfile.gettempdir(), "ncpp-fuzz-%d-%d.c" % (seed, i))
                with open(keep, "wb") as f:
                    f.write(text.encode("latin-1"))
                bad += " (input saved as %s)" % keep
            s.record("fuzz", "case %d" % i, bad)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ncpp", default=os.path.join(ROOT, "build/host/bin/ncpp"))
    ap.add_argument("--quick", action="store_true")
    ap.add_argument("--fuzz-seconds", type=int, default=None)
    ap.add_argument("--random", type=int, default=None)
    ap.add_argument("--fuzz-only", action="store_true")
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    s = Suite(os.path.abspath(a.ncpp))
    if not a.fuzz_only:
        directed(s)
        behaviour(s)
        repo_files(s)
        system_headers(s)
        external(s, a.quick)
        count = a.random if a.random is not None else (300 if a.quick else 4000)
        random_programs(s, count, a.seed)
        random_programs(s, count, a.seed, spacing_program, "s.c", "random-space")
        random_programs(s, count // 2, a.seed, asm_program, "r.S", "random-asm")
        random_expressions(s, 4 if a.quick else 40, a.seed)
    seconds = a.fuzz_seconds if a.fuzz_seconds is not None else (10 if a.quick else 45)
    fuzz(s, 10 ** 6, seconds, a.seed)
    for group, name, problem in s.failures[:40]:
        print("FAIL [%s] %s: %s" % (group, name, problem))
    for group, n in s.count.items():
        bad = sum(1 for f in s.failures if f[0] == group)
        both = s.rejected.get(group, 0)
        print("%-12s %6d tests, %d failed%s" % (
            group, n, bad, " (%d rejected by both)" % both if both else ""))
    sys.exit(1 if s.failures else 0)


if __name__ == "__main__":
    main()
