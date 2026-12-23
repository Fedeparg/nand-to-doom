#!/usr/bin/env python3
"""riscv-arch-test (3.10.0): our own small harness instead of riscof.

  run.py --dut emu|chip [--summary FILE] [-v] [PATTERN...]     PATTERN e.g. 'privilege/*'

Every applicable test is built once; the same ELF runs on the reference (the official Sail
RISC-V model, image n2d-archtest:1, configured from MACHINE.md in `sail_config`) and on the
device under test. The signature regions must be equal word for word.

Our simulators have no signature dump: the DUT's signature is the ELF's initial contents of
[begin_signature, end_signature) with every store of its retirement trace applied in order.
The chip additionally runs in lock-step with the emulator.

Needs tools/dk, the image n2d-archtest:1 and target/release/n2d-emu (and n2d-chip).
Heavy: the caller wraps it in tools/heavy."""
import argparse
import fnmatch
import json
import os
import re
import shutil
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.realpath(os.path.join(HERE, "../../.."))
OUT = os.path.join(ROOT, "build/archtest")
IMAGE = "n2d-archtest:1"
SAIL = "/opt/sail/bin/sail_riscv_sim"
# What the machine implements (MACHINE.md section 1), in the form the tests' regexes expect.
ISA = "RV32IMAZicsr_Zifencei"
# Conditions of RVTEST_CASE other than the ISA string.
PROPERTIES = {"hw_data_misaligned_support": "False"}
WHY = {
    "hw_data_misaligned_support:=True":
        "needs misaligned loads/stores/jumps to work in hardware; by contract they trap",
    "regex(.*I.*C.*)": "needs the C extension, which the machine does not have",
}
MAX_INSTR = 20_000_000


def third_party():
    p = os.environ.get("N2D_THIRD_PARTY")
    if not p:
        g = subprocess.run(["git", "-C", ROOT, "rev-parse", "--path-format=absolute", "--git-common-dir"],
                           check=True, capture_output=True, text=True).stdout.strip()
        p = os.path.join(os.path.dirname(g), "third_party")
    return os.path.realpath(p)


def select(path):
    """(defines, None) for an applicable test, (None, reason) otherwise."""
    text = open(path, encoding="latin-1").read()
    defines, reasons = [], []
    cases = re.findall(r'RVTEST_CASE\(\s*\w+\s*,\s*"([^"]*)"', text)
    for cond in cases:
        items = [i.strip() for i in cond.lstrip("/ ").split(";") if i.strip()]
        ok, defs = True, []
        for item in items:
            if m := re.fullmatch(r"check ISA:=regex\((.*)\)", item):
                if not re.match(m[1], ISA):
                    ok = False
                    reasons.append(f"regex({m[1]})")
            elif m := re.fullmatch(r"check (\w+):=(\w+)", item):
                if PROPERTIES[m[1]] != m[2]:
                    ok = False
                    reasons.append(f"{m[1]}:={m[2]}")
            elif m := re.fullmatch(r"def (\w+)=(\w+)", item):
                defs.append(f"-D{m[1]}={m[2]}")
            else:
                raise SystemExit(f"archtest: {path}: unknown condition {item!r}")
        if ok:
            defines += [d for d in defs if d not in defines]
    if not cases:
        raise SystemExit(f"archtest: {path}: no RVTEST_CASE")
    if defines:
        return defines, None
    return None, "; ".join(dict.fromkeys(WHY.get(r, "condition not met: " + r) for r in reasons))


def sail_config():
    """The reference's default configuration, reduced to what MACHINE.md says the machine is."""
    text = subprocess.run(["docker", "run", "--rm", "--network", "none", "--memory", "1g", IMAGE,
                           SAIL, "--rv32", "--print-default-config"], check=True, capture_output=True, text=True).stdout
    c = json.loads("\n".join(l for l in text.split("\n") if not l.lstrip().startswith("//")))

    def u64(v):
        return {"len": 64, "value": f"0x{v:016x}"}
    b = c["base"]
    b["mcounteren_writable_bits"]["value"] = b["scounteren_writable_bits"]["value"] = "0x0000_0007"
    b["writable_hpm_counters"]["value"] = "0x0000_0000"
    b["mcountinhibit"]["supported"] = False
    b["hpmevent_width_bits"] = 32
    b["medeleg"]["delegatable_bits"] = u64(0xB3FF)      # MACHINE.md section 8
    # mtval: faulting address for address/access/page faults, instruction bits for illegal
    # instruction, 0 otherwise (MACHINE.md section 1)
    for k in b["xtval_nonzero"]:
        if k in ("software_breakpoint", "hardware_breakpoint", "virtual_instruction", "software_check",
                 "hardware_error"):
            b["xtval_nonzero"][k] = False
    keep = {"M", "A", "S", "U", "Zicntr", "Zicsr", "Zifencei", "Sstc", "Svbare", "Svade", "Sv32"}
    for name, e in c["extensions"].items():
        if isinstance(e, dict) and "supported" in e:
            e["supported"] = name in keep
        if "mutable_misa" in e:                         # misa is read-only
            e["mutable_misa"] = False
    c["extensions"]["V"]["support_level"] = "Disabled"
    for e in c["extensions"]["Stateen"].values():
        if isinstance(e, dict) and "supported" in e:
            e["supported"] = False
    m = c["memory"]
    m["physaddr_bits"] = 34
    m["asidlen"] = 0
    m["pmp"].update(count=0, usable_count=0)
    misaligned = {"Some": "AlignmentException"}         # misaligned accesses trap
    for k in m["misaligned"]["exceptions"]:
        m["misaligned"]["exceptions"][k] = misaligned
    for r in m["regions"]:
        a = r["attributes"]["misaligned_exceptions"]
        a["load_store"] = a["vector"] = misaligned
        a["amo"] = a["lrsc"] = "AlignmentException"
    c["platform"]["archid"] = 0x4E324431
    c["platform"]["impid"] = 1
    return c


def symbols(path):
    """(PT_LOAD segments [(vaddr, bytes)], {symbol: value}) of a little-endian ELF32."""
    d = open(path, "rb").read()
    phoff, shoff = struct.unpack_from("<II", d, 28)
    phentsize, phnum, shentsize, shnum = struct.unpack_from("<HHHH", d, 42)
    load = []
    for i in range(phnum):
        kind, off, va, _, filesz = struct.unpack_from("<IIIII", d, phoff + i * phentsize)
        if kind == 1:
            load.append((va, d[off:off + filesz]))
    sec = [struct.unpack_from("<IIIIIIIIII", d, shoff + i * shentsize) for i in range(shnum)]
    syms = {}
    for s in sec:
        if s[1] == 2:
            strtab = sec[s[6]]
            for off in range(s[4], s[4] + s[5], 16):
                name, value = struct.unpack_from("<II", d, off)
                end = d.index(b"\0", strtab[4] + name)
                syms[d[strtab[4] + name:end].decode("latin-1")] = value
    return load, syms


def signature(elf, trace):
    """Signature words from the initial image plus the stores of a canonical trace file."""
    load, syms = symbols(elf)
    lo, hi = syms["begin_signature"], syms["end_signature"]
    mem = bytearray(hi - lo)
    for va, data in load:
        a, b = max(va, lo), min(va + len(data), hi)
        if a < b:
            mem[a - lo:b - lo] = data[a - va:b - va]
    store = re.compile(r" m([124])\[([0-9a-f]{8})\]=([0-9a-f]{8})")
    with open(trace) as f:
        for line in f:
            if m := store.search(line):
                n, a, v = int(m[1]), int(m[2], 16), int(m[3], 16)
                for i in range(n):
                    if lo <= a + i < hi:
                        mem[a + i - lo] = v >> (8 * i) & 0xFF
    return [f"{w:08x}" for (w,) in struct.iter_unpack("<I", bytes(mem))]


def build(tests, suite):
    """Compile in one container run."""
    env = os.path.join(suite, "env")
    script = ["set -u"]
    for name, src, defs in tests:
        script.append(" ".join(
            ["riscv64-unknown-elf-gcc", "-march=rv32ima_zicsr_zifencei", "-mabi=ilp32", "-mno-relax", "-static", "-nostdlib",
             "-nostartfiles", "-mcmodel=medany", "-Wl,--no-relax", "-Wl,--no-warn-rwx-segments", "-DXLEN=32", "-DFLEN=32", *defs,
             "-I", env, "-I", HERE, "-T", os.path.join(HERE, "link.ld"), src, "-o", f"{OUT}/elf/{name}.elf",
             f"2>{OUT}/elf/{name}.log", f"|| echo FAILED {name}", "&"]))
        if len(script) % 4 == 0:
            script.append("wait")
    script.append("wait")
    open(f"{OUT}/build.sh", "w").write("\n".join(script) + "\n")
    subprocess.run([os.path.join(ROOT, "tools/dk"), "sh", f"{OUT}/build.sh"], cwd=ROOT, check=True)


def reference(names):
    """Run the reference on every ELF, in one container. Signatures go to OUT/ref/NAME.sig."""
    json.dump(sail_config(), open(f"{OUT}/sail.json", "w"), indent=1)
    script = [f"{SAIL} --config {OUT}/sail.json --validate-config >/dev/null || exit 9"]
    for n in names:
        script.append(f"timeout 120 {SAIL} --config {OUT}/sail.json --inst-limit {MAX_INSTR} "
                      f"--test-signature {OUT}/ref/{n}.sig --signature-granularity 4 {OUT}/elf/{n}.elf "
                      f">{OUT}/ref/{n}.log 2>&1; echo $? >{OUT}/ref/{n}.status")
    open(f"{OUT}/ref.sh", "w").write("\n".join(script) + "\n")
    subprocess.run(["docker", "run", "--rm", "--init", "--network", "none", "--memory", "2g", "--cpus", "3",
                    "--user", f"{os.getuid()}:{os.getgid()}", "-v", f"{ROOT}:{ROOT}", IMAGE,
                    "sh", f"{OUT}/ref.sh"], check=True)


def run_dut(dut, name):
    """None if the DUT finished, else what happened."""
    elf, trace = f"{OUT}/elf/{name}.elf", f"{OUT}/{dut}/{name}.trace"
    if dut == "emu":
        cmd = [f"{ROOT}/target/release/n2d-emu", "--kernel", elf, "--tohost", "--deterministic",
               "--max-instr", str(MAX_INSTR), "--trace", trace]
    else:
        cmd = [f"{ROOT}/target/release/n2d-chip", "--lockstep", "--tohost", "--ram", "16384",
               "--max-cycles", str(MAX_INSTR), "--trace", trace, elf]
    try:
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
    except subprocess.TimeoutExpired:
        return "timeout"
    open(f"{OUT}/{dut}/{name}.log", "wb").write(r.stdout)
    if r.returncode:
        return f"exit status {r.returncode}: " + r.stdout.decode("latin-1").strip()[-300:]
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dut", choices=["emu", "chip"], required=True)
    ap.add_argument("--summary")
    ap.add_argument("-v", action="store_true")
    ap.add_argument("patterns", nargs="*")
    a = ap.parse_args()
    suite = os.path.join(third_party(), "riscv-arch-test/riscv-test-suite")
    if not os.path.isdir(suite):
        sys.exit("riscv-arch-test not found: run tools/third_party/fetch riscv-arch-test")
    if subprocess.run(["docker", "image", "inspect", "--format", ".", IMAGE], capture_output=True).returncode:
        sys.exit(f"archtest: image {IMAGE} is missing; see tools/docker/Dockerfile.archtest")
    shutil.rmtree(OUT, ignore_errors=True)
    for d in ("elf", "ref", a.dut):
        os.makedirs(f"{OUT}/{d}")

    tests, excluded = [], {}
    base = os.path.join(suite, "rv32i_m")
    for group in sorted(g for g in os.listdir(base) if os.path.isdir(os.path.join(base, g))):
        d = os.path.join(base, group, "src")
        if group == "pmp32":
            d = os.path.join(base, group)
        for f in sorted(os.listdir(d)):
            if not f.endswith(".S"):
                continue
            label = f"{group}/{f[:-2]}"
            if a.patterns and not any(fnmatch.fnmatch(label, p) for p in a.patterns):
                continue
            if group == "pmp32":
                excluded[label] = "needs PMP, which the machine does not have"
                continue
            defs, why = select(os.path.join(d, f))
            if why:
                excluded[label] = why
                continue
            name = f"{group}-{f[:-2]}"
            tests.append((name, os.path.join(d, f), defs))

    build(tests, suite)
    failures, passed = {}, []
    built = [n for n, _, _ in tests if os.path.exists(f"{OUT}/elf/{n}.elf")]
    reference(built)
    for name, _, _ in tests:
        label = name.replace("-", "/", 1)
        if name not in built:
            failures[label] = "does not build: " + open(f"{OUT}/elf/{name}.log").read()[-300:]
            continue
        status = open(f"{OUT}/ref/{name}.status").read().strip()
        try:
            want = open(f"{OUT}/ref/{name}.sig").read().split()
        except OSError:
            want = []
        if status != "0" or not want:
            failures[label] = f"REFERENCE failed (status {status}, {len(want)} words)"
            continue
        bad = run_dut(a.dut, name)
        if not bad:
            got = signature(f"{OUT}/elf/{name}.elf", f"{OUT}/{a.dut}/{name}.trace")
            diff = [i for i, (x, y) in enumerate(zip(got, want)) if x != y]
            if len(got) != len(want):
                bad = f"signature has {len(got)} words, reference {len(want)}"
            elif diff:
                i = diff[0]
                bad = f"{len(diff)} of {len(want)} words differ, first at word {i}: {got[i]} want {want[i]}"
        os.path.exists(f"{OUT}/{a.dut}/{name}.trace") and os.remove(f"{OUT}/{a.dut}/{name}.trace")
        if bad:
            failures[label] = bad
        else:
            passed.append(label)
        if a.v or bad:
            print(f"{'FAIL' if bad else 'pass'} {label} {bad or f'({len(want)} words)'}", flush=True)

    print(f"arch-test {a.dut}: {len(passed)} passed, {len(failures)} failed, {len(excluded)} excluded")
    for n, why in sorted(excluded.items()):
        if not n.startswith("pmp32/"):
            print(f"excluded {n}: {why}")
    if a.summary:
        json.dump({"total": len(passed) + len(failures) + len(excluded), "passed": len(passed),
                   "failures": sorted(map(list, failures.items())),
                   "exclusions": sorted(map(list, excluded.items()))}, open(a.summary, "w"), indent=1)
    sys.exit(1 if failures or not passed else 0)


if __name__ == "__main__":
    main()
