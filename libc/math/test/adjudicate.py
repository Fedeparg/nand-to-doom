#!/usr/bin/env python3
"""The exact judge: true error, in ulps, of the cases sampled by host_test.

usage: adjudicate.py samples-file   (prints a markdown table)

Reference values come from gen/exact.py (decimal, 60+ digits, no libm).
Exit status 1 if any sampled case is more than LIMIT ulp off.
"""
import os
import sys
from decimal import Decimal as D

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "gen"))
sys.dont_write_bytecode = True
import exact as X  # noqa: E402

LIMIT = D("1.0")

ONE = {
    "cbrt": X.cbrt, "exp": X.exp, "exp2": X.exp2, "expm1": X.expm1,
    "log": X.ln, "log2": X.log2, "log10": X.log10, "log1p": X.log1p,
    "sin": X.sin, "cos": X.cos, "tan": X.tan, "asin": X.asin, "acos": X.acos,
    "atan": X.atan, "sinh": X.sinh, "cosh": X.cosh, "tanh": X.tanh,
    "asinh": X.asinh, "acosh": X.acosh, "atanh": X.atanh,
}
TWO = {"pow": X.power, "atan2": X.atan2, "hypot": X.hypot}

MAXD = D(sys.float_info.max)


def error(true, got):
    """|got - true| in units of the last place of true."""
    a = abs(true)
    if a > MAXD:
        e = 1023
    else:
        f = float(a)
        e = -1022
        if f:
            import math
            e = math.frexp(f)[1] - 1
            if D(f) > a and D(2) ** e > a:  # rounded up across a binade
                e -= 1
            e = max(e, -1022)
    ulp = D(2) ** (e - 52)
    if got in (float("inf"), float("-inf")):
        edge = D(2) ** 1024
        if a >= MAXD + D(2) ** 970 and (got > 0) == (true > 0):
            return D(0)
        return abs(edge - a) / ulp
    return abs(D(got) - true) / ulp


def main():
    stats = {}
    for line in open(sys.argv[1]):
        name, x, y, got = line.split()
        x, y, got = (float.fromhex(v) if "n" not in v else float(v) for v in (x, y, got))
        if got != got or x != x or y != y or abs(x) == float("inf") or abs(y) == float("inf"):
            continue  # special values are compared with the host directly
        if name in ONE:
            if name in ("log", "log2", "log10") and x <= 0:
                continue
            if name == "log1p" and x <= -1 or name == "atanh" and abs(x) >= 1:
                continue
            if name in ("exp", "exp2", "expm1", "sinh", "cosh") and abs(x) > 1e5:
                x = 1e5 if x > 0 else -1e5  # same result, cheaper reference
            true = ONE[name](D(x))
        else:
            if name == "pow":
                if x == 0:
                    continue
                t = X.ln(D(abs(x))) * D(y)
                if t > 800 or t < -800:
                    continue
            true = TWO[name](D(x), D(y))
        err = error(true, got)
        s = stats.setdefault(name, [0, 0, 0, 0, D(0), None])
        s[0] += 1
        s[1] += err > D("0.5")
        s[2] += err > D("0.75")
        s[3] += err > LIMIT
        if err > s[4]:
            s[4], s[5] = err, (x, y)
    print("## double, true error on sampled cases\n")
    print("Exact reference (`gen/exact.py`). The sample is drawn from the runs above, half of")
    print("it from the cases where we differ from the host, so the fractions are pessimistic.\n")
    print("| function | cases | >0.5 ulp | >0.75 ulp | >1 ulp | max ulp | worst arguments |")
    print("|---|---|---|---|---|---|---|")
    bad = 0
    for name, (n, a, b, c, m, w) in stats.items():
        args = "`%s`" % w[0].hex() if name in ONE else "`%s`, `%s`" % (w[0].hex(), w[1].hex())
        print("| %s | %d | %d | %d | %d | %.3f | %s |" % (name, n, a, b, c, m, args if w else ""))
        if c:
            bad += 1
            sys.stderr.write("FAIL %s: %.3f ulp at %s\n" % (name, m, args))
    sys.stderr.write("adjudicate: %d functions above %s ulp\n" % (bad, LIMIT))
    return 1 if bad else 0


sys.exit(main())
