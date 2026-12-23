#!/usr/bin/env python3
"""Do the checks notice? Puts one bug at a time into a copy of the chip and runs the check that must catch it.

usage: seeded.py [NAME...]     from anywhere, after `make -C rtl programs emu-diff-quick`

Every entry of BUGS is an edit (the old text must occur exactly once) and the runs to make: a command, the exit status
it must end with, and words that must appear in its output. A run expected to end with 0 records what does NOT see the
bug, that is, why the other check exists; if it starts to fail, the comment is out of date, not the chip."""
import os, shutil, subprocess, sys

ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../.."))
OUT, BIN = f"{ROOT}/build/rtl", f"{ROOT}/target/release"
DEVICES = f"--lockstep --disk {OUT}/disk.img --events {ROOT}/rtl/tests/devices.events {OUT}/devices.elf"
QUICK = f"{OUT}/emu-diff-quick --halt --max-cycles 20000000"

BUGS = {
    # Harmless while a disk command holds the bus: the same word is read again and again, and the trace stays the same.
    "fetch-without-ready": ("core/core.nhdl",
        "bus.valid = chain || (fetching && reachable);",
        "bus.valid = chain || (fetching && reachable) || (state == State.Mem && !amo_first && reachable);",
        [(f"n2d-chip {DEVICES}", 4, "a request while the bus is busy")]),
    # Loads and stores go to the same wrong place, so no program can tell and every record is right.
    "swapped-address-lines": ("machine.nhdl",
        "ram.addr = trunc(a[30:2]);",
        "ram.addr = trunc(a[30:23] ++ a[20] ++ a[21] ++ a[22] ++ a[19:2]);",
        [(f"riscv-tests {QUICK}", 1, "words of memory differ"),
         (f"n2d-chip --lockstep {OUT}/emu-diff-quick/code.elf", 3, "words of memory differ")]),
    # The caches are right and the memory behind them wrong.
    "waiting-store-forgets-its-bytes": ("soc/memory.nhdl",
        "let w_be = if storing { r_be } else { be };",
        "let w_be = if storing { 0b1111 } else { be };",
        [(f"n2d-chip --latency 6 {DEVICES}", 0, ""), (f"riscv-tests {QUICK}", 0, ""),
         (f"riscv-tests {QUICK} --latency 7", 1, "Mismatch")]),
    # Only self-modifying code sees it: directed/code.S.
    "stores-miss-the-instruction-cache": ("soc/memory.nhdl",
        "inst icache = Cache<clog2(WORDS), LINES>(addr: addr, read: en && !write && fetch, write: en && write,",
        "inst icache = Cache<clog2(WORDS), LINES>(addr: addr, read: en && !write && fetch, write: 0,",
        [(f"n2d-chip --latency 6 {DEVICES}", 0, ""), (f"riscv-tests {QUICK}", 0, ""),
         (f"riscv-tests {QUICK} --latency 7", 1, "code.elf  Mismatch")]),
}


def main():
    bad = 0
    for name in sys.argv[1:] or BUGS:
        file, old, new, runs = BUGS[name]
        copy = f"{OUT}/seeded/{name}"
        shutil.rmtree(copy, ignore_errors=True)
        shutil.copytree(f"{ROOT}/rtl", f"{copy}/rtl")
        path = f"{copy}/rtl/{file}"
        text = open(path).read()
        if text.count(old) != 1:
            print(f"{name}: the text to replace occurs {text.count(old)} times in {file}")
            bad += 1
            continue
        with open(path, "w") as f:
            f.write(text.replace(old, new))
        for command, status, words in runs:
            r = subprocess.run(f"{BIN}/{command}", shell=True, env=os.environ | {"N2D_RTL": f"{copy}/rtl"},
                               stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                               errors="replace")
            ok = r.returncode == status and words in r.stdout
            bad += not ok
            what = command.replace(f"{ROOT}/", "")
            print(f"{'ok  ' if ok else 'FAIL'} {name}: status {r.returncode}, expected {status}: {what}")
            if not ok:
                print("\n".join("      " + l for l in r.stdout.splitlines()[-12:]))
    sys.exit(bad != 0)


main()
