"""Shared host side of the compiler test runners.

Compiles on the host with ncc -S, then sends everything to ONE container run
(batch.py) that assembles, links and executes under qemu-riscv32.

NCC_TOOLCHAIN=n2d: our nas, nar and nld assemble and link on the host instead (not the
files that GCC compiles). Then N2D_EMU=path/of/n2d-emu runs everything without a container."""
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


OWN = os.environ.get("NCC_TOOLCHAIN", "gnu") == "n2d"
EMU = os.environ.get("N2D_EMU")


def tool(name, *args):
    """Runs one of our host tools. Returns (status, output)."""
    p = subprocess.run([os.path.join(BIN, name), *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return p.returncode, p.stdout.decode("latin-1")


def assemble(src, obj):
    if src.endswith(".S"):
        pre = obj + ".s"
        rc, out = tool("ncc", "-nostdinc", "-E", "-o", pre, src)
        if rc:
            return rc, out
        src = pre
    return tool("nas", "-o", obj, src)


def own_support(work, support):
    """Start file and library made with nas and nar."""
    objs = []
    for i, s in enumerate(support):
        objs.append(os.path.join(work, f"own{i}.o"))
        rc, out = assemble(s, objs[-1])
        if rc:
            sys.exit(f"harness: nas {s}: {out}")
    lib = os.path.join(work, "libown.a")
    rc, out = tool("nar", "rcs", lib, *objs[1:])
    if rc:
        sys.exit("harness: nar: " + out)
    return objs[0], lib


def own_link(work, t, start, lib):
    """Assembles and links one test. Returns a failure result or None (t["exe"] is set)."""
    base = os.path.join(work, t["name"].replace("/", "_"))
    objs = []
    for i, s in enumerate(t["srcs"]):
        objs.append(f"{base}.{i}.o")
        rc, out = assemble(s, objs[-1])
        if rc:
            return {"stage": "nas", "rc": rc, "out": out[:4000]}
    rc, out = tool("nld", "-static", "-Ttext=0x10000", "-o", base + ".elf", start, *objs, lib)
    if rc:
        return {"stage": "nld", "rc": rc, "out": out[:4000]}
    t["exe"] = base + ".elf"
    os.chmod(t["exe"], 0o755)           # QEMU refuses it otherwise
    return None


def run_batch(work):
    if EMU and all("exe" in t for t in json.load(open(os.path.join(work, "manifest.json")))["tests"]):
        subprocess.check_call([sys.executable, os.path.join(HERE, "batch.py"), work, EMU, "--user"], cwd=TOP)
    else:
        subprocess.check_call([dk(), "python3", os.path.join(HERE, "batch.py"), work], cwd=TOP)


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
    if OWN:
        start, lib = own_support(work, support)
        todo = [t for t in batch if not any(s.endswith(".c") for s in t["srcs"])]
        with ThreadPoolExecutor(JOBS) as ex:
            for t, bad in zip(todo, ex.map(lambda t: own_link(work, t, start, lib), todo)):
                if bad:
                    results[t["name"]] = bad
        batch = [t for t in batch if t["name"] not in results]
    nours = len(batch)
    if reference:
        batch += [{**t, "gcc": True} for t in tests]
    json.dump({"jobs": JOBS, "support": support, "gcc_support": SUPPORT, "include": INCLUDE,
               "tests": batch}, open(os.path.join(work, "manifest.json"), "w"))
    run_batch(work)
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


def report(suite, results, judge, excluded, skipped=None, verbose=True):
    """judge(name, result) -> None if passed, else a reason. excluded: {name: reason}, decided in
    advance; skipped: the same, for what turned out at run time to have no reference."""
    skipped = skipped or {}
    fails = []
    for name in sorted(results):
        why = judge(name, results[name])
        if why:
            fails.append((name, why))
    if verbose:
        for name, why in fails:
            print(f"FAIL {name}: {why}")
    print(f"{suite}: {len(results) - len(fails)} passed, {len(fails)} failed, "
          f"{len(excluded)} excluded" + (f", {len(skipped)} skipped" if skipped else ""))
    os.makedirs(os.path.join(TOP, "build/cctest"), exist_ok=True)
    json.dump({"suite": suite, "passed": len(results) - len(fails),
               "failed": [list(f) for f in fails],
               "excluded": [list(e) for e in sorted(excluded.items())],
               "skipped": [list(e) for e in sorted(skipped.items())]},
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
