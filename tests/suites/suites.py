"""The suite table and the parsers that turn each runner's output into counts.

A suite is a list of parts; a part is one shell command (run from the repository root) short
enough to be a heavy-queue turn of its own, plus the parser of its output. A parser returns
{passed, failed, skipped, failures: [[name, why]], exclusions: [[name, why]], skips: [[name, why]]}.
The counts always come from the runner's own report, never from its exit status."""
import json
import os
import re

ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../.."))
EMU = os.path.join(ROOT, "target/release/n2d-emu")
# what the default toolchain (or TOOLCHAIN=) builds for the machine, as in mk/toolchain.mk
TDIR = "build/target" if os.environ.get("TOOLCHAIN", "n2d") == "gnu" else "build/target-n2d"


def result(passed=0, failed=0, skipped=0, failures=(), exclusions=(), skips=()):
    return {"passed": passed, "failed": failed, "skipped": skipped, "failures": [list(x) for x in failures],
            "exclusions": [list(x) for x in exclusions], "skips": [list(x) for x in skips]}


def add(a, b):
    for k in ("passed", "failed", "skipped"):
        a[k] += b[k]
    for k in ("failures", "exclusions", "skips"):
        a[k] += [x for x in b[k] if x not in a[k]]
    return a


# ---- parsers ----------------------------------------------------------------------------------

def cargo(out):
    r = result()
    for m in re.finditer(r"^test result: \w+\. (\d+) passed; (\d+) failed; (\d+) ignored", out, re.M):
        r["passed"] += int(m[1])
        r["failed"] += int(m[2])
        r["skipped"] += int(m[3])
    r["failures"] = [[n, "see the log"] for n in re.findall(r"^test (\S+) \.\.\. FAILED", out, re.M)]
    r["skips"] = [[n, (why or "#[ignore]").strip(", ")] for n, why in
                  re.findall(r"^test (\S+) \.\.\. ignored(.*)$", out, re.M)]
    return r


def lines(ok, bad=r"^(?:FAIL|not ok|NOT CAUGHT)\b[ :-]*(.*)$"):
    """One check per matching line."""
    def parse(out):
        fails = re.findall(bad, out, re.M)
        return result(len(re.findall(ok, out, re.M)), len(fails), failures=[[f.strip()[:200], ""] for f in fails])
    return parse


def totals(*patterns, names=r"^(?:FAIL|not ok)\b[ :-]*(.*)$"):
    """Sum every summary line; each pattern has groups `passed` and `failed`."""
    def parse(out):
        r = result()
        for p in patterns:
            for m in re.finditer(p, out, re.M):
                r["passed"] += int(m["passed"])
                r["failed"] += int(m["failed"])
        r["failures"] = [[f.strip()[:200], ""] for f in re.findall(names, out, re.M)]
        for what in re.findall(r"^SKIP\s+(.*)$", out, re.M):
            r["skipped"] += 1
            r["skips"].append([what.split(":")[0], what])
        return r
    return parse


def cc_summary(name, skip_excluded=False):
    """build/cctest/NAME.summary.json, written by cc/tests/harness.py (removed before the part)."""
    def parse(out):
        with open(os.path.join(ROOT, f"build/cctest/{name}.summary.json")) as f:
            s = json.load(f)
        r = result(s["passed"], len(s["failed"]), failures=s["failed"])
        if skip_excluded:       # csmith reports programs whose reference run failed
            r["skipped"], r["skips"] = len(s["excluded"]), s["excluded"]
        else:
            r["exclusions"] = s["excluded"]
        return r
    parse.summary = f"build/cctest/{name}.summary.json"
    return parse


def riscv_table(out):
    """The tables of tests/riscv-tests/run and of the chip's riscv-tests binary (one per run)."""
    r = result()
    for m in re.finditer(r"^total\s+(\d+)\s+(\d+)\s+(\d+)\s*$", out, re.M):
        r["passed"] += int(m[1])
        r["failed"] += int(m[2])
    r["exclusions"] = sorted({(n, w) for n, w in re.findall(r"^(\S+)\s+excluded: (.*)$", out, re.M)})
    r["exclusions"] = [list(x) for x in r["exclusions"]]
    r["failures"] = [[n, w] for n, w in re.findall(r"^(\S+)  ((?:FAIL|Mismatch|Budget|ToHost|Halt|Running).*)$",
                                                   out, re.M)]
    return r


def cpp(out):
    r = result()
    for m in re.finditer(r"^(\S+)\s+(\d+) tests, (\d+) failed", out, re.M):
        r["passed"] += int(m[2]) - int(m[3])
        r["failed"] += int(m[3])
    r["failures"] = [[n, w[:200]] for n, w in re.findall(r"^FAIL \[\S+\] (.*?): (.*)$", out, re.M)]
    r["exclusions"] = [list(x) for x in re.findall(r"^excluded: (.*?): (.*)$", out, re.M)]
    r["skips"] = [["note", n] for n in re.findall(r"^note: (.*)$", out, re.M)]
    r["skipped"] = len(r["skips"])
    return r


def rt(out):
    """libc/rt host_test: one row per operation: name, vectors, mismatches."""
    rows = {}
    for name, bad in re.findall(r"^(\S+)\s+\d{6,}\s+(\d+)\s*$", out, re.M):
        rows[name] = rows.get(name, 0) + int(bad)
    bad = [[n, f"{v} mismatches"] for n, v in rows.items() if v]
    return result(len(rows) - len(bad), len(bad), failures=bad)


def rt_log(out):
    """`make -C libc/rt test` prints the table of the host run."""
    return rt(out)


def libm(out):
    """Rows of the accuracy tables (one per function and judge), less the failures both judges report."""
    host = re.search(r"^host_test: \d+ cases per function, (\d+) failures", out, re.M)
    exact = re.search(r"^adjudicate: (\d+) functions above", out, re.M)
    if not host or not exact:
        return result()
    rows = [n for n in re.findall(r"^\| (\w+) \|", out, re.M) if n != "function"]
    bad = int(host[1]) + int(exact[1])
    return result(len(rows) - min(bad, len(rows)), bad,
                  failures=[[f, ""] for f in re.findall(r"^FAIL (.*)$", out, re.M)])


def arch(dut):
    def parse(out):
        with open(os.path.join(ROOT, f"build/suites/arch-{dut}.summary.json")) as f:
            s = json.load(f)
        return result(s["passed"], len(s["failures"]), failures=s["failures"], exclusions=s["exclusions"])
    parse.summary = f"build/suites/arch-{dut}.summary.json"
    return parse


def counted(n, ok):
    """A runner that stops at the first failure and runs `n` checks: the rest count as skipped."""
    def parse(out):
        done = min(len(re.findall(ok, out, re.M)), n)
        rest = n - done
        r = result(done, min(rest, 1), max(rest - 1, 0))
        if rest:
            r["failures"] = [[f"check {done + 1} of {n}", out.strip().split("\n")[-1][:200]]]
        return r
    return parse


def checks(*patterns, names=r"^\s*FAIL (.*)$"):
    """Summary lines with `all` checks of which `failed` failed."""
    def parse(out):
        r = result()
        for p in patterns:
            for m in re.finditer(p, out, re.M):
                r["passed"] += int(m["all"]) - int(m["failed"])
                r["failed"] += int(m["failed"])
        r["failures"] = [[f.strip()[:200], ""] for f in re.findall(names, out, re.M)]
        return r
    return parse


def rtl_modules():
    """How many modules `make -C rtl equiv` checks: the MODULES list of its Makefile."""
    with open(os.path.join(ROOT, "rtl/Makefile")) as f:
        text = f.read().replace("\\\n", " ")
    return len(re.search(r"^MODULES := (.*)$", text, re.M)[1].split())


def chip_kernel(out):
    r = lines(r"^ok \d+ - ", r"^not ok \d+ - (.*)$")(out)
    plan = re.search(r"^1\.\.(\d+)", out, re.M)
    if not plan or int(plan[1]) != r["passed"] + r["failed"]:
        r["failed"] += 1
        r["failures"].append(["TAP plan", "missing or not completed"])
    return r


# ---- suites -----------------------------------------------------------------------------------

COMMON = ["include", "contracts", "Cargo.toml", "Cargo.lock", "tools/dk", "tools/docker/Dockerfile"]
HW = ["rtl", "crates", "tests/riscv-tests"]
CC = ["cc", "libc/rt"]
OS = ["kernel", "fs", "net", "libc", "crates", "tests/kernel", "user/mini"]
SW = OS + ["cc", "user", "tests/user"]

BUILD_EMU = "cargo build --release -q -p n2d-emu && "
BUILD_CHIP = "cargo build --release -q -p n2d-emu -p n2d-hdl -p chip-tb && "
CCT = "make -s -C cc/tests tools && "

SUITES = []


def suite(id, layer, what, judge, paths, parts, quick=False, unit="tests"):
    SUITES.append({"id": id, "layer": layer, "what": what, "judge": judge, "paths": COMMON + paths,
                   "quick": quick, "unit": unit,
                   "parts": [{"name": n, "cmd": c, "timeout": t, "parse": p, "expect": EXPECTED.get(id, t // 3)}
                             for n, c, t, p in parts]})


# Seconds a part is expected to take (measured on this machine), for `--budget`; default: a third of its limit.
EXPECTED = {"cc-c-torture": 150, "cc-c-torture-n2d": 150, "cc-csmith": 250, "kernel": 560, "chip-kernel": 800,
            "libc-math": 60, "libc-rt": 60, "chip-arch-test": 60, "hdl-tests": 120,
            "fs-long": 300, "doom": 350, "e2e": 120, "e2e-doom": 150, "desktop": 300, "emu-web": 60}


L_HW, L_EMU, L_CC, L_OS, L_DESK, L_DOOM = ("HDL and chip", "Emulator", "Compiler, binutils, libc",
                                           "Operating system", "Desktop", "Doom and browser")
L_EXTRA = "Extras"
LAYERS = [L_HW, L_EMU, L_CC, L_OS, L_DESK, L_DOOM, L_EXTRA]

# -- HDL and chip
suite("hdl-tests", L_HW, "HDL language, elaboration, both simulators; chip module tests",
      "own tests (gate vs fast simulator, models)", ["crates"],
      [("cargo", "cargo test --release -p n2d-hdl -p chip-tb", 600, cargo)], quick=True)
suite("chip-equiv", L_HW, "every chip module: gate netlist proven equal to the fast simulator for every state and input (SAT), "
      "plus random simulation", "own SAT prover; gate simulator vs fast simulator", ["rtl", "crates"],
      [("equiv", BUILD_CHIP + "make -C rtl equiv", 600, counted(rtl_modules(), r"^equiv: \S+ ok:"))],
      quick=True, unit="modules")
suite("chip-programs", L_HW, "bare-metal programs on the circuit (gate and fast)", "our emulator, in lock-step",
      HW, [("programs", BUILD_CHIP + "make -C rtl programs", 600, counted(5, r"^lock-step: \d+ records compared"))],
      quick=True, unit="runs")
suite("chip-riscv-tests", L_HW, "riscv-tests on the circuit (all; slow RAM sample; gate sample)",
      "riscv-tests verdicts + our emulator in lock-step", HW,
      [("run", BUILD_CHIP + "make -C rtl riscv-tests", 900, riscv_table)], unit="test runs")
suite("chip-torture", L_HW, "100 random programs on the circuit (+ every 4th with slow RAM)",
      "our emulator, in lock-step", HW,
      [("seeds100", BUILD_CHIP + "make -C rtl torture SEEDS=100", 900, riscv_table)], unit="program runs")
suite("chip-arch-test", L_HW, "riscv-arch-test 3.10.0 on the circuit", "Sail RISC-V 0.17.1 (signatures)",
      HW + ["tests/suites/archtest", "tools/docker/Dockerfile.archtest"],
      [("run", BUILD_CHIP + "python3 -I tests/suites/archtest/run.py --dut chip --summary build/suites/arch-chip.summary.json",
        900, arch("chip"))])
suite("chip-kernel", L_HW, "our kernel booted from ROM and disk on the circuit, quick in-system suite",
      "kernel's own tests (not in lock-step)", HW + ["kernel", "fs", "net", "libc/rt"],
      [("boot", BUILD_CHIP + "make -s -C kernel all && build/host/bin/mkdisk -k " + TDIR + "/kernel-quick.elf -s 16 "
        "-o build/suites/chip-quick.img && target/release/n2d-chip --stats --rom " + TDIR + "/rom.bin "
        "--disk build/suites/chip-quick.img --max-cycles 2000000000 -", 1200, chip_kernel)])

# -- emulator
suite("emu-tests", L_EMU, "emulator and trace library tests", "own tests", ["crates"],
      [("cargo", "cargo test --release -p n2d-emu -p n2d-cosim", 600, cargo)], quick=True)
suite("emu-riscv-tests", L_EMU, "official riscv-tests (rv32 ui um ua mi si; p and v)", "riscv-tests", HW,
      [("run", "tests/riscv-tests/run", 600, riscv_table)], quick=True)
suite("emu-arch-test", L_EMU, "riscv-arch-test 3.10.0 on the emulator", "Sail RISC-V 0.17.1 (signatures)",
      ["crates", "tests/suites/archtest", "tools/docker/Dockerfile.archtest"],
      [("run", BUILD_EMU + "python3 -I tests/suites/archtest/run.py --dut emu --summary build/suites/arch-emu.summary.json",
        900, arch("emu"))], quick=True)
suite("emu-web", L_EMU, "WASM build in headless Chrome", "own page tests, WASM.md exports",
      ["crates", "web", "tools"], [("web", "make -C web test", 600, lines(r"^(?:PASS\b|wasm: \d+ contract functions)"))], unit="checks")

suite("emu-diff", L_EMU, "directed and 400 random programs, every trap and the data memory compared",
      "QEMU system mode", ["crates", "tests/emu-diff"],
      [("seeds1-400", "tests/emu-diff/run 1 400", 700,
        totals(r"^emu-diff: (?P<passed>\d+) equal, (?P<failed>\d+) different", names=r"^DIFFERENT: (.*)$"))],
      unit="programs")

# -- compiler
suite("cc-regress", L_CC, "curated regressions (3 configurations), diagnostics, ABI and self-compile gate",
      "output recorded from RISC-V GCC", CC,
      [("gnu", CCT + "cc/tests/run-regress", 300, cc_summary("regress")),
       ("regs2", CCT + "NCC1_FLAGS=-regs=2 cc/tests/run-regress", 300, cc_summary("regress")),
       ("n2d", CCT + "NCC_TOOLCHAIN=n2d cc/tests/run-regress", 300, cc_summary("regress")),
       ("errors", CCT + "cc/tests/run-errors --fuzz 200", 300,
        totals(r"^errors: (?P<passed>\d+) passed, (?P<failed>\d+) failed", names=r"^FAIL (.*)$"))],
      quick=True)
suite("cc-c-testsuite", L_CC, "c-testsuite single-exec", "c-testsuite expected output (GCC-built suite)", CC,
      [("run", CCT + "cc/tests/run-c-testsuite", 600, cc_summary("c-testsuite"))], quick=True)
for _id, _env, _what in (("cc-c-torture", "", "GNU as/ld"), ("cc-c-torture-n2d", "NCC_TOOLCHAIN=n2d ", "our nas/nld")):
    suite(_id, L_CC, f"gcc.c-torture execute, {_what}, -O0", "gcc.c-torture (self-checking), QEMU", CC,
          [(f"part{k}", f"{CCT}{_env}cc/tests/run-c-torture --part {k}/4", 600, cc_summary("c-torture"))
           for k in range(1, 5)])
suite("cc-csmith", L_CC, "400 Csmith programs (seeds 1, 1001, 2001, 3001; 100 each)",
      "RISC-V GCC under QEMU (checksums)", CC,
      [(f"seed{s}", f"{CCT}cc/tests/run-csmith 100 {s}", 900, cc_summary("csmith", skip_excluded=True))
       for s in (1, 1001, 2001, 3001)], unit="programs")
suite("cc-abi", L_CC, "generated caller/callee pairs mixed with GCC objects", "RISC-V GCC", CC,
      [("gnu", CCT + "cc/tests/run-abi 20 500", 600, cc_summary("abi")),
       ("n2d", CCT + "NCC_TOOLCHAIN=n2d cc/tests/run-abi 20 500", 600, cc_summary("abi"))], unit="programs")
_self = totals(r"^selfhost: (?P<passed>\d+) files identical .*, (?P<failed>\d+) differ", names=r"^FAIL (.*)$")
suite("cc-selfhost", L_CC, "ncc1 compiles itself; stage 2 output byte-identical", "fixed point (cmp)", CC,
      [("gnu", CCT + "cc/tests/run-selfhost", 900, _self),
       ("n2d", CCT + "NCC_TOOLCHAIN=n2d cc/tests/run-selfhost", 900, _self)], unit="files")
_ktests = totals(r"^(?:kernel|network) tests: (?P<passed>\d+) passed, (?P<failed>\d+) failed", names=r"^FAIL (.*)$")
suite("cc-kernel", L_CC, "kernel built only with our toolchain, its tests on QEMU", "kernel tests on QEMU",
      CC + ["kernel", "fs", "net", "tests/kernel"], [("O0", "cc/tests/run-kernel", 900, _ktests)])
suite("cc-cpp", L_CC, "preprocessor differential (directed, corpus, random, fuzz)", "gcc -E", ["cc/cpp"],
      [("test", "make -C cc/cpp test", 600, cpp)])
suite("cc-as", L_CC, "assembler: encoding corpus, round trips, fuzz, self-host", "GNU as/objdump", ["cc/as", "cc/ncc1", "cc/ld"],
      [("test", "make -C cc/as test", 1200, lines(r"^ok\b"))], unit="checks")
suite("cc-ld", L_CC, "linker: recorded layout, interop matrix", "GNU ld/readelf, QEMU", CC + [],
      [("test", "make -C cc/ld test", 900, lines(r"^ok\b"))], unit="checks")
suite("cc-ar", L_CC, "archiver", "recorded expectations", ["cc/ar"],
      [("check", "make -C cc/ar check", 300, lines(r"^ok\b"))], quick=True, unit="checks")
suite("libc-host", L_CC, "libc host differential tests (SCALE=20) under ASan/UBSan", "host libc", ["libc"],
      [("host", "make -C libc host-check SCALE=20", 900,
        checks(r"^\S+\s+(?P<all>\d+) checks, (?P<failed>\d+) failed$"))], unit="checks")
suite("libc-qemu", L_CC, "libc programs on rv32", "recorded output, QEMU user mode", ["libc"],
      [("qemu", "make -C libc qemu-test", 600,
        totals(r"^(?:qemu|user mode): (?P<passed>\d+) passed, (?P<failed>\d+) failed", names=r"^FAIL (.*)$"))], unit="programs")
suite("libc-kernel", L_CC, "POSIX layer on our kernel", "QEMU system mode", ["libc", "kernel", "fs", "net"],
      [("kernel", "make -C libc kernel-test", 600, lines(r"^kernel: posix test passed", r"^kernel: FAIL(.*)$"))],
      unit="programs")
suite("libc-rt", L_CC, "runtime library: soft float and 64-bit arithmetic, 71 functions", "host FPU", ["libc/rt"],
      [("test", "make -C libc/rt test", 1200, rt_log)], unit="operations")
suite("libc-math", L_CC, "libm accuracy and special values", "exact arithmetic / host libm", ["libc"],
      [("test", "make -C libc/math test; s=$?; cat libc/math/ACCURACY.md; git diff --stat --exit-code libc/math/ACCURACY.md || "
        "git checkout -q libc/math/ACCURACY.md; exit $s", 1500, libm)],
      unit="table rows")

# -- operating system
_fs = lines(r"^(?:tools: all passed|unit: all passed|diff.*all equal|crash: \d+ workloads|fuzz: \d+ corrupted|caught by|ok\b)")
suite("fs-check", L_OS, "n2fs gate: tools, unit, differential, power cuts, fuzz (ASan)", "model and host FS",
      ["fs"], [("check", "make -C fs check", 600, _fs)], quick=True, unit="checks")
suite("fs-long", L_OS, "n2fs long unit, differential, crash and fuzz runs; mutation test", "model and host FS",
      ["fs"], [("unit-diff", "make -C fs test-unit test-diff", 900, _fs),
               ("crash", "make -C fs test-crash", 600, _fs),
               ("fuzz", "make -C fs test-fuzz", 600, _fs),
               ("mutants", "make -C fs test-mutants", 900, _fs)], unit="checks")
_net = checks(r"^n2net tests: (?P<all>\d+) checks, (?P<failed>\d+) failures", names=r"^(?:not ok|FAIL) (.*)$")


def net(out):
    return add(_net(out), totals(r"^interop: (?P<passed>\d+) passed, (?P<failed>\d+) failed", names=r"(?!)")(out))


suite("net", L_OS, "n2net TCP/IP: protocol tests, random loss, fuzz (ASan); interop with Linux", "Linux TAP stack",
      ["net"], [("test", "make -C net test", 900, net)], unit="checks")
def kernel_test(out):
    """make stops at the first failing step: say what then did not run, so a small total is not read as all."""
    r = _ktests(out)
    if r["failed"] and "for o in" not in out:
        r["failures"].append(["(not run)", "make stopped at the failure above: the later steps and the other optimisation levels did not run"])
    return r


suite("kernel", L_OS, "boot, in-system POSIX tests, tty, shell, panics, -O0; same on our emulator",
      "kernel tests on QEMU and n2d-emu", OS,
      [("test", BUILD_EMU + f"make -C kernel test EMU={EMU}", 1500, kernel_test)])


suite("kernel-fuzz", L_OS, "random system calls; the kernel survives and leaks nothing (fixed seeds)",
      "kernel's own invariants, on QEMU", OS + ["user/mini"],
      [("qemu", "make -s -C kernel all && tools/dk python3 tests/kernel/run.py --fuzz --fuzz-long " + TDIR, 900,
        _ktests)], unit="runs")


def user(out):
    r = totals(r"^user host tests: (?P<passed>\d+) passed, (?P<failed>\d+) failed",
               r"^user target cases: (?P<passed>\d+) ok, (?P<failed>\d+) not ok",
               names=r"^(?:FAIL|not ok -) (.*)$")(out)
    return add(r, lines(r"^ok - console/", r"^not ok - (console/.*)$")(out))


suite("user", L_OS, "shell and utilities: host differential, then inside the system", "dash/coreutils, n2d-emu", SW,
      [("test", BUILD_EMU + f"make -C user test EMU={EMU}", 900, user)], unit="cases")

# -- desktop
def desktop(out):
    """tests/desktop: host tests ("X of Y passed"), then the scripted session on the emulator."""
    r = result()
    host = re.search(r"^desktop, host: (\d+) of (\d+) passed", out, re.M)
    emu = re.search(r"^desktop, emulator: (\d+) steps passed(, then a failure)?", out, re.M)
    if host:
        r = result(int(host[1]), int(host[2]) - int(host[1]))
    if emu:
        r["passed"] += int(emu[1])
        r["failed"] += bool(emu[2])
    elif host:
        r["failed"] += 1
        r["failures"].append(["desktop on the emulator", "did not run to its end"])
    r["failures"] += [[f.strip()[:200], ""] for f in re.findall(r"^FAIL (.*)$", out, re.M)]
    for what in re.findall(r"^skip (.*)$", out, re.M):
        r["skipped"] += 1
        r["skips"].append([what.split(":")[0], what])
    return r


suite("desktop", L_DESK, "window server, terminal, editor, browser: on the host (sanitizers), then on our system",
      "own scripts and golden screenshots", SW + ["desktop", "tests/desktop"],
      [("test", BUILD_EMU + "make -C user install && make -C fs all && make -C kernel all && make -C desktop test",
        900, desktop)], unit="tests and steps")

_sh = lines(r"^(?:gen0: \d+ files built|hello: \d+ lines as expected|gen[12]: \d+ files built inside)", r"^FAIL (.*)$")
suite("selfhost", L_OS, "the system rebuilds itself inside itself, installs the result, boots it and rebuilds again",
      "fixed point (cmp of every file of generations 0, 1 and 2)", SW + ["rom", "desktop", "ports", "mk", "tests/selfhost"],
      [("gen0", BUILD_EMU + f"N2D_EMU={EMU} tests/selfhost/run gen0 hello", 600, _sh),
       ("gen1", f"N2D_EMU={EMU} tests/selfhost/run gen1", 1450, _sh),
       ("gen2", f"N2D_EMU={EMU} tests/selfhost/run gen2", 1450, _sh),
       ("compare", "tests/selfhost/run compare", 60,
        totals(r"^selfhost: (?P<passed>\d+) files identical .*, (?P<failed>\d+) differ", names=r"^FAIL (.*)$"))],
      unit="files")

# -- Doom and browser
suite("doom", L_DOOM, "four Freedoom demos: frame, palette, state hash every tic; play and screenshots",
      "x86-64 reference build of the same game", SW + ["ports", "tests/doom"],
      [("demos", BUILD_EMU + f"make -C ports/doom test EMU={EMU}", 900, lines(r"^PASS\b", r"^FAIL (.*)$"))],
      unit="checks")
suite("e2e", L_DOOM, "demo image booted and used in headless Chrome", "own page script (screenshots)",
      SW + ["web", "tools", "tests/e2e", "ports", "desktop"],
      [("e2e", "make image && python3 -I tests/e2e/run", 900, lines(r"^ok ", r"^FAIL (.*)$"))], unit="checks")
def e2e_skips(out):
    r = lines(r"^ok ", r"^FAIL (.*)$")(out)
    for what in re.findall(r"^SKIP[: ]\s*(.*)$", out, re.M):
        r["skipped"] += 1
        r["skips"].append(["e2e", what])
    return r


suite("e2e-doom", L_DOOM, "Doom played in the demo page: canvas against the reference build", "x86-64 reference build",
      SW + ["web", "tools", "tests/e2e", "ports", "desktop"],
      [("doom", "make image && make -C ports/doom all && python3 -I tests/e2e/doom", 900, e2e_skips)], unit="checks")
suite("e2e-desktop", L_DOOM, "the desktop in the demo page: mouse, keyboard, windows, Doom from its menu",
      "own page script, golden picture", SW + ["web", "tools", "tests/e2e", "tests/desktop", "ports", "desktop"],
      [("desktop", "make image && python3 -I tests/e2e/desktop", 900, e2e_skips)], unit="checks")


# -- Extras
def llm(out):
    r = lines(r"^ok ", r"^FAIL (.*)$")(out)
    for what in re.findall(r"^SKIP\s+(.*)$", out, re.M):
        r["skipped"] += 1
        r["skips"].append(["llm", what])
    return r


suite("llm", L_EXTRA, "small language model: tokenizer, gradient check, resume, float vs integer inference, "
      "perplexity, host vs machine token streams (docs/LLM.md)", "float reference, finite differences, n2d-emu",
      SW + ["tools/llm", "tests/llm"],
      [("test", BUILD_EMU + f"make -C user/llm test EMU={EMU}", 600, llm)], unit="checks")
