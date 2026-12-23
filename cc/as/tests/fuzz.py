#!/usr/bin/env python3
"""Mutation fuzzing of nas, ndis, nld and nar built with ASan and UBSan: they must
exit with a diagnostic (0 or 1) on damaged input, never crash or hang.
Usage: fuzz.py [iterations]   (from anywhere; needs a host gcc)."""
import os
import random
import subprocess
import sys
import tempfile

cc = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SOURCES = {
    "nas": ["as/nas.c", "as/expr.c", "as/insn.c", "as/obj.c", "as/isa.c"],
    "ndis": ["as/ndis.c", "as/isa.c"],
    "nld": ["ld/nld.c", "ld/input.c", "ld/layout.c"],
    "nar": ["ar/nar.c"],
}


def mutate(rnd, data):
    d = bytearray(data)
    for _ in range(rnd.choice([1, 1, 2, 4, 16])):
        if not d:
            break
        i = rnd.randrange(len(d))
        kind = rnd.randrange(5)
        if kind == 0:
            d[i] = rnd.randrange(256)
        elif kind == 1:
            d[i:i + 4] = rnd.choice([b"\xff\xff\xff\xff", b"\0\0\0\0", b"\0\0\0\x80",
                                     b"\xf0\xff\0\0"])
        elif kind == 2:
            del d[i:i + rnd.randrange(1, 64)]
        elif kind == 3:
            j = rnd.randrange(len(d))
            d[i:i] = d[j:j + rnd.randrange(1, 64)]
        else:
            d[i:i] = rnd.choice([b"(", b")", b",", b"\"", b"'", b":", b";", b"%lo(", b"-",
                                 b"999999999999", b".", b"\n", b" 1f", b"/*", b"\\"])
    return bytes(d)


def main():
    iterations = int(sys.argv[1]) if len(sys.argv) > 1 else 1500
    rnd = random.Random(7)
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0:exitcode=99",
               UBSAN_OPTIONS="halt_on_error=1:exitcode=98")
    with tempfile.TemporaryDirectory() as tmp:
        for tool, src in SOURCES.items():
            subprocess.check_call(
                ["gcc", "-std=c99", "-O1", "-g", "-fsanitize=address,undefined", "-o",
                 os.path.join(tmp, tool)] + [os.path.join(cc, s) for s in src])

        def run(args):
            return subprocess.run(args, cwd=tmp, env=env, timeout=30, capture_output=True)

        texts = []
        objects = []
        for name in ["as/tests/roundtrip.s", "ld/tests/host/start.s", "ld/tests/host/other.s",
                     "ld/tests/host/unused.s", "as/tests/corpus.s"]:
            path = os.path.join(cc, name)
            with open(path, "rb") as f:
                texts.append(f.read().replace(b".zero 4200", b".zero 42"))
            obj = f"o{len(objects)}.o"
            run([os.path.join(tmp, "nas"), path, "-o", obj])
            objects.append(obj)
        run([os.path.join(tmp, "nar"), "rcs", "lib.a"] + objects[2:4])
        seeds = {}
        for name in objects + ["lib.a"]:
            with open(os.path.join(tmp, name), "rb") as f:
                seeds[name] = f.read()

        bad = 0
        for i in range(iterations):
            which = rnd.choice(["nas", "nas", "ndis", "nld", "nld", "nar"])
            if which == "nas":
                data = mutate(rnd, rnd.choice(texts))
                args = ["nas", "in", "-o", "out.o"]
            elif which == "nar":
                data = mutate(rnd, seeds["lib.a"])
                args = ["nar", rnd.choice(["t", "s"]), "in"]
            elif which == "ndis":
                data = mutate(rnd, seeds[rnd.choice(objects)])
                args = ["ndis", rnd.choice(["-c", "-s"]), "in"]
            elif rnd.random() < 0.3:
                data = mutate(rnd, seeds["lib.a"])
                args = ["nld", "-o", "out", "o1.o", "o2.o", "in"]
            else:
                k = rnd.choice([1, 2])
                data = mutate(rnd, seeds[objects[k]])
                args = ["nld", "-o", "out", "in", objects[3 - k], "lib.a"]
            with open(os.path.join(tmp, "in"), "wb") as f:
                f.write(data)
            try:
                r = run([os.path.join(tmp, args[0])] + args[1:])
                status, log = r.returncode, r.stderr
            except subprocess.TimeoutExpired:
                status, log = "timeout", b""
            if status not in (0, 1):
                bad += 1
                kept = os.path.join(os.path.dirname(cc), "build", "fuzz")
                os.makedirs(kept, exist_ok=True)
                keep = os.path.join(kept, f"fail-{i}")
                with open(keep, "wb") as f:
                    f.write(data)
                print(f"FAIL #{i} {' '.join(args)} status {status}, input saved to {keep}")
                print(log.decode(errors="replace")[:1500])
                if bad >= 5:
                    break
        print(f"{'FAIL' if bad else 'ok'} fuzz: {i + 1} inputs, {bad} crashes or hangs")
        return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
