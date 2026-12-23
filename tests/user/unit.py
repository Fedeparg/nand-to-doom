#!/usr/bin/env python3
"""Randomized tests of the pure code, through the host build: unit.py HBIN

The regex engine against the host grep, patterns against dash's case, diff
against the host diff, and the shell parser fed with token soup (it may refuse
it, but must not crash). UNIT_SEED and UNIT_N choose the sample."""
import os
import random
import resource
import signal
import subprocess
import sys
import tempfile

SEED = int(os.environ.get("UNIT_SEED", "1"))
N = int(os.environ.get("UNIT_N", "600"))
ENV = {"PATH": "/usr/bin:/bin", "LC_ALL": "C", "ASAN_OPTIONS": "detect_leaks=0"}


def run(args, data=b"", cwd=None, env=ENV, timeout=20):
    try:
        p = subprocess.run(args, input=data, cwd=cwd, env=env, timeout=timeout,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    except subprocess.TimeoutExpired:
        return b"", "timeout", b""
    return p.stdout, p.returncode, p.stderr


def crashed(status, err):
    return b"Sanitizer" in err or b"runtime error:" in err or (status != "timeout" and status < 0)


def atom(rnd, ere, depth):
    k = rnd.randrange(10 if depth < 2 else 7)
    if k < 4:
        return rnd.choice("abc")
    if k == 4:
        return "."
    if k == 5:
        return rnd.choice(["[ab]", "[^a]", "[a-c]", "[[:alpha:]]", "[[:digit:]]", "[]x]"])
    if k == 6:
        return rnd.choice(["\\.", "1", "x", " "])
    inner = sequence(rnd, ere, depth + 1)
    if ere:
        if k == 9:
            inner += "|" + sequence(rnd, ere, depth + 1)
        return f"({inner})"
    return f"\\({inner}\\)"


def sequence(rnd, ere, depth):
    out = ""
    for _ in range(rnd.randint(1, 3)):
        out += atom(rnd, ere, depth)
        if rnd.random() < 0.3:
            choices = ["*", "+", "?", "{2}", "{1,3}", "{0,}"] if ere else ["*", "\\{2\\}", "\\{1,3\\}"]
            out += rnd.choice(choices)
    return out


def regex(hbin, rnd):
    failures = 0
    for i in range(N):
        ere = i % 2
        pattern = sequence(rnd, ere, 0)
        if rnd.random() < 0.2:
            pattern = "^" + pattern
        if rnd.random() < 0.2:
            pattern += "$"
        if rnd.random() < 0.1 and not ere:
            pattern = "\\([ab]\\)" + pattern.lstrip("^") + "\\1"
        data = "".join("".join(rnd.choice("aabbc1 x.]") for _ in range(rnd.randint(0, 9))) + "\n"
                       for _ in range(12)).encode()
        for extra in ([], ["-o"]):
            args = extra + (["-E"] if ere else []) + ["-e", pattern]
            want, ws, _ = run(["/usr/bin/grep"] + args, data)
            if ws not in (0, 1):
                continue
            got, gs, err = run([f"{hbin}/grep"] + args, data)
            if got != want or gs != ws or crashed(gs, err):
                failures += 1
                if failures <= 8:
                    print(f"FAIL regex grep {args}: {data!r}\n   want {want!r} {ws}\n   got {got!r} {gs} {err[-400:]!r}")
                break
    return failures


def glob_patterns(hbin, rnd, work):
    def piece():
        return rnd.choice(["a", "b", "c", "*", "?", "[ab]", "[!a]", "[a-c]", "\\*", ".", "/", "'?'", "[", "]"])

    script = ""
    for _ in range(N):
        pattern = "".join(piece() for _ in range(rnd.randint(1, 5)))
        word = "".join(rnd.choice("abc*?./[]") for _ in range(rnd.randint(0, 6)))
        script += f"case '{word}' in {pattern}) echo y;; *) echo n;; esac\n"
    path = os.path.join(work, "case.sh")
    with open(path, "w") as f:
        f.write(script)
    want, ws, _ = run(["/usr/bin/dash", path])
    got, gs, err = run([f"{hbin}/sh", path])
    if got == want and gs == ws and not crashed(gs, err):
        return 0
    lines = script.split("\n")
    a, b = want.split(b"\n"), got.split(b"\n")
    bad = [lines[i] for i in range(min(len(a), len(b))) if a[i] != b[i] and i < len(lines)]
    print(f"FAIL patterns: status {gs} (want {ws}), {len(bad)} differ, e.g. {bad[:5]} {err[-400:]!r}")
    return 1


def diff(hbin, rnd, work):
    failures = 0
    for _ in range(N // 3):
        a = [rnd.choice("abcde") for _ in range(rnd.randint(0, 30))]
        b = list(a)
        for _ in range(rnd.randint(0, 8)):
            at = rnd.randint(0, len(b))
            if rnd.random() < 0.5 and b:
                del b[min(at, len(b) - 1)]
            else:
                b.insert(at, rnd.choice("abcdef"))
        for name, lines in (("a", a), ("b", b)):
            with open(os.path.join(work, name), "w") as f:
                f.write("".join(x + "\n" for x in lines))
        want, ws, _ = run(["/usr/bin/diff", "-d", "a", "b"], cwd=work)
        got, gs, err = run([f"{hbin}/diff", "a", "b"], cwd=work)

        def count(out, mark):
            return sum(1 for x in out.split(b"\n") if x.startswith(mark))

        same = gs == ws and all(count(got, m) == count(want, m) for m in (b"< ", b"> "))
        if not same or crashed(gs, err):
            failures += 1
            if failures <= 5:
                print(f"FAIL diff {a} {b}: status {gs} (want {ws}) {got!r} want {want!r} {err[-400:]!r}")
    return failures


def parser(hbin, rnd, work):
    words = ["if", "then", "elif", "else", "fi", "while", "do", "done", "for", "in", "case", "esac",
             "(", ")", "{", "}", ";", ";;", "&&", "||", "|", "!", "<", ">", "<<E", "E", '"', "'", "$(",
             "`", "${", "}", "$((", "))", "#", "\\", "$", "a", "b", "x=", "echo", "f()", "*", "\n", "\n"]
    failures = 0
    for i in range(N):
        script = "".join(rnd.choice(words) + rnd.choice([" ", " ", ""]) for _ in range(rnd.randint(1, 14)))
        d = os.path.join(work, f"p{i}")
        os.mkdir(d)
        path = os.path.join(d, "s")
        with open(path, "w") as f:
            f.write(script + "\n")
        _, status, err = run([f"{hbin}/sh", path], cwd=d, env=dict(ENV, PATH=hbin), timeout=10)
        if status == "timeout" or crashed(status, err):
            failures += 1
            if failures <= 5:
                print(f"FAIL parser {script!r}: status {status} {err[-600:]!r}")
    return failures


def full_disk(hbin):
    """A here-document that does not fit is an error, not a shorter document."""
    def limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (1000, 1000))
    script = "wc -c <<E\n" + "x" * 5000 + "\nE\necho status $?\n"
    p = subprocess.run([f"{hbin}/sh", "-c", script], env=dict(ENV, PATH=hbin), preexec_fn=limit,
                       stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20)
    if p.stdout == b"status 2\n" and b"here-document" in p.stderr:
        return 0
    print(f"FAIL full disk: {p.stdout!r} {p.stderr[-300:]!r}")
    return 1


def main():
    hbin = os.path.abspath(sys.argv[1])
    total = 0
    with tempfile.TemporaryDirectory(prefix="n2dunit") as work:
        for name, test in (("regex", lambda r: regex(hbin, r)),
                           ("patterns", lambda r: glob_patterns(hbin, r, work)),
                           ("diff", lambda r: diff(hbin, r, work)),
                           ("parser", lambda r: parser(hbin, r, work)),
                           ("full disk", lambda r: full_disk(hbin))):
            failures = test(random.Random(f"{SEED}/{name}"))
            print(f"unit {name}: {'ok' if not failures else f'{failures} failed'}")
            total += failures
    sys.exit(1 if total else 0)


if __name__ == "__main__":
    main()
