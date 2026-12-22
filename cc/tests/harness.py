"""Shared host side of the compiler test runners.

Compiles on the host with ncc -S, then sends everything to ONE container run
(batch.py) that assembles, links and executes under qemu-riscv32."""
import glob
import json
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.dirname(os.path.dirname(HERE))
BIN = os.environ.get("NCC_BIN", os.path.join(TOP, "build/host/bin"))  # e.g. a sanitised build
INCLUDE = os.path.join(HERE, "support/include")
SUPPORT = [os.path.join(HERE, "support/start.S"), os.path.join(HERE, "support/lib.c")]
RT = sorted(glob.glob(os.path.join(TOP, "libc/rt/*.c")))   # our runtime library, compiled by ncc1
JOBS = int(os.environ.get("JOBS", "3"))
CFLAGS = os.environ.get("NCC1_FLAGS", "").split()       # e.g. "-O1" or "-regs=6"


def dk():
    d = os.environ.get("NCC_DK", os.path.join(TOP, "tools/dk"))
    if not os.path.exists(d):
        sys.exit("harness: tools/dk not found (set NCC_DK)")
    return d


def compile_s(src, out, flags=(), timeout=30):
    """C to assembly with our compiler. Returns (ok, message)."""
    pre = out + ".i"
    env = dict(os.environ)
    cmd = [os.path.join(BIN, "ncc"), "-w", "-nostdinc", "-I", INCLUDE, *flags, "-E", "-o", pre, src]
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    if p.returncode:
        return False, "cpp: " + p.stdout.decode("latin-1")
    cmd = [os.path.join(BIN, "ncc1"), "-w", "-verify-ir", *CFLAGS, "-o", out, pre]
    try:
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    except subprocess.TimeoutExpired:
        return False, "ncc1: timeout"
    if p.returncode < 0:
        return False, f"ncc1: CRASH signal {-p.returncode}"
    if p.returncode:
        return False, "ncc1: " + p.stdout.decode("latin-1")
    os.remove(pre)
    return True, ""


def run_tests(suite, tests, reference=False):
    """tests: dicts with name, srcs and optionally flags, args, stdin, timeout.
    Returns {name: {"stage","rc","out"[, "ref"]}}; stage "ncc1" = did not compile."""
    work = os.path.join(TOP, "build/cctest", suite)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    support = [SUPPORT[0]]
    for s in SUPPORT[1:] + RT:
        o = os.path.join(work, "support_" + os.path.basename(s)[:-2] + ".s")
        ok, msg = compile_s(s, o, ["-I", os.path.dirname(s)])
        if not ok:
            sys.exit("harness: support library: " + msg)
        support.append(o)
    results, batch = {}, []

    def comp(t):
        outs = []
        for i, s in enumerate(t["srcs"]):
            if not s.endswith(".c") or t.get("gcc_srcs", {}).get(s):
                outs.append(s)
                continue
            o = os.path.join(work, f"{t['name'].replace('/', '_')}.{i}.s")
            ok, msg = compile_s(s, o, t.get("flags", ()))
            if not ok:
                return t, None, msg
            outs.append(o)
        return t, outs, ""

    with ThreadPoolExecutor(JOBS) as ex:
        for t, outs, msg in ex.map(comp, tests):
            if outs is None:
                results[t["name"]] = {"stage": "ncc1", "rc": 1, "out": msg}
            else:
                batch.append({**t, "srcs": outs})
    nours = len(batch)
    if reference:
        batch += [{**t, "gcc": True} for t in tests]
    json.dump({"jobs": JOBS, "support": support, "gcc_support": SUPPORT, "include": INCLUDE,
               "tests": batch}, open(os.path.join(work, "manifest.json"), "w"))
    subprocess.check_call([dk(), "python3", os.path.join(HERE, "batch.py"), work], cwd=TOP)
    res = json.load(open(os.path.join(work, "results.json")))
    for t, r in zip(batch[:nours], res[:nours]):
        results[t["name"]] = r
    for t, r in zip(batch[nours:], res[nours:]):
        results.setdefault(t["name"], {"stage": "?", "rc": 1, "out": ""})["ref"] = r
    return results


def read_exclusions(path):
    """Lines 'name reason...'; '#' starts a comment."""
    ex = {}
    if os.path.exists(path):
        for line in open(path):
            line = line.split("#")[0].strip()
            if line:
                name, _, why = line.partition(" ")
                ex[name] = why.strip()
    return ex


def report(suite, results, judge, excluded, verbose=True):
    """judge(name, result) -> None if passed, else a reason."""
    fails = []
    for name in sorted(results):
        why = judge(name, results[name])
        if why:
            fails.append((name, why))
    if verbose:
        for name, why in fails:
            print(f"FAIL {name}: {why}")
    print(f"{suite}: {len(results) - len(fails)} passed, {len(fails)} failed, "
          f"{len(excluded)} excluded")
    os.makedirs(os.path.join(TOP, "build/cctest"), exist_ok=True)
    json.dump({"suite": suite, "passed": len(results) - len(fails),
               "failed": [list(f) for f in fails],
               "excluded": [list(e) for e in sorted(excluded.items())]},
              open(os.path.join(TOP, f"build/cctest/{suite}.summary.json"), "w"), indent=1)
    return 1 if fails else 0


def describe(r):
    first = r["out"].strip().split("\n")
    return f"{r['stage']} rc={r['rc']}: " + " | ".join(first[:3])[:300]


def third_party(name):
    """third_party/ of this tree, or the one of the main checkout."""
    common = subprocess.check_output(["git", "rev-parse", "--path-format=absolute", "--git-common-dir"],
                                     cwd=TOP, text=True).strip()
    for top in (TOP, os.path.dirname(common)):
        d = os.path.join(top, "third_party", name)
        if os.path.isdir(d):
            return d
    sys.exit(f"harness: third_party/{name} is missing: run tools/third_party/fetch {name}")
