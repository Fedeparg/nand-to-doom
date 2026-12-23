#!/usr/bin/env python3
"""Runs inside the toolchain container: assemble, link and run many tests.

usage: batch.py WORKDIR [RUNNER...]   (WORKDIR/manifest.json in, WORKDIR/results.json out)
manifest: {"jobs": N, "support": [files], "gcc_support": [files], "include": dir,
           "tests": [{"name", "srcs": [...], "gcc": bool, "flags": [...], "args": [...],
                      "stdin": path or null, "timeout": secs,
                      "exe": already linked program}]}
Our tests link only our own code; the reference build ("gcc": true) uses libgcc.
.s and .S files are assembled; .c files are compiled by the RISC-V GCC (the judge).
"""
import json
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ARCH = ["-march=rv32ima_zicsr_zifencei", "-mabi=ilp32"]
GCC = ["riscv64-unknown-elf-gcc", *ARCH, "-mno-relax", "-funsigned-char", "-ffreestanding",
       "-nostdinc", "-w", "-O1", "-fno-builtin", "-ffp-contract=off", "-fcommon", "-fpermissive"]


def sh(cmd, timeout=60, **kw):
    try:
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout, **kw)
        return p.returncode, p.stdout
    except subprocess.TimeoutExpired as e:
        return 124, e.stdout or b""


def build(src, obj, include, flags):
    if src.endswith(".c"):
        cmd = [*GCC, "-I", include, *flags, "-c", src, "-o", obj]
    elif src.endswith(".S"):
        cmd = ["riscv64-unknown-elf-gcc", *ARCH, "-mno-relax", "-c", src, "-o", obj]
    else:
        cmd = ["riscv64-unknown-elf-as", *ARCH, "-mno-relax", src, "-o", obj]
    return sh(cmd)


def main():
    work = sys.argv[1]
    runner = sys.argv[2:] or ["qemu-riscv32"]
    man = json.load(open(os.path.join(work, "manifest.json")))
    libgcc = ""
    if any(t.get("gcc") for t in man["tests"]):
        libgcc = subprocess.check_output(
            ["riscv64-unknown-elf-gcc", "-march=rv32im", "-mabi=ilp32", "-print-libgcc-file-name"],
            text=True).strip()

    def archive(key):
        objs = []
        for i, s in enumerate(man[key]):
            o = os.path.join(work, f"{key}{i}.o")
            rc, out = build(s, o, man["include"], [])
            if rc:
                sys.exit(f"batch: cannot build {s}:\n{out.decode(errors='replace')}")
            objs.append(o)
        lib = os.path.join(work, key + ".a")
        if os.path.exists(lib):
            os.remove(lib)
        subprocess.check_call(["riscv64-unknown-elf-ar", "rcs", lib, *objs])
        return lib, objs[0]             # objs[0] is start.o

    libs = {}
    if not all("exe" in t for t in man["tests"] if not t.get("gcc")):
        libs[False] = archive("support")
    if any(t.get("gcc") for t in man["tests"]):
        libs[True] = archive("gcc_support")

    def execute(t, exe):
        stdin = open(t["stdin"], "rb") if t.get("stdin") else subprocess.DEVNULL
        rc, out = sh([*runner, exe, *t.get("args", [])], t.get("timeout", 10), stdin=stdin, cwd=work)
        if not t.get("keep"):
            os.remove(exe)
        return {"stage": "run", "rc": rc, "out": out.decode("latin-1")[:200000]}

    def one(t):
        if "exe" in t:
            return execute(t, t["exe"])
        base = os.path.join(work, t["name"].replace("/", "_") + (".ref" if t.get("gcc") else ""))
        objs = []
        for i, s in enumerate(t["srcs"]):
            o = f"{base}.{i}.o"
            rc, out = build(s, o, man["include"], t.get("flags", []))
            if rc:
                return {"stage": "as" if s.endswith(".s") else "gcc", "rc": rc,
                        "out": out.decode("latin-1")[:4000]}
            objs.append(o)
        lib, start = libs[bool(t.get("gcc"))]
        exe = base + ".elf"
        rc, out = sh(["riscv64-unknown-elf-ld", "-melf32lriscv", "--no-relax", "-static", "-o", exe,
                      "-Ttext=0x10000", start, *objs, "--start-group", lib, *([libgcc] if t.get("gcc") else []),
                      "--end-group"])
        for o in objs:
            os.remove(o)
        if rc:
            return {"stage": "ld", "rc": rc, "out": out.decode("latin-1")[:4000]}
        return execute(t, exe)

    with ThreadPoolExecutor(man.get("jobs", 3)) as ex:
        res = list(ex.map(one, man["tests"]))
    json.dump(res, open(os.path.join(work, "results.json"), "w"))


main()
