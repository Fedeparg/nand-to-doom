#!/usr/bin/env python3
"""Host tests of the userland: host.py HBIN

Every case of cases/*.t is a shell script run in an empty directory. It is run
twice on the host: with dash and the host's coreutils (the judges), and with our
sh and our tools, built natively with sanitizers (HBIN). Standard output and the
exit status must agree. Our side has only HBIN in PATH: a tool of ours that is
missing fails its cases instead of being replaced by the host's. Cases that fail are listed; the exit status is 0 only if
all pass. Also runs the unit tests of the pure code (unit.py)."""
import glob
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def load_cases():
    cases = []
    for path in sorted(glob.glob(os.path.join(HERE, "cases", "*.t"))):
        group = os.path.splitext(os.path.basename(path))[0]
        name, body = None, []
        for line in open(path).read().split("\n"):
            if line.startswith("#### "):
                if name:
                    cases.append((f"{group}/{name}", "\n".join(body) + "\n"))
                name, body = line[5:].strip(), []
            else:
                body.append(line)
        if name:
            cases.append((f"{group}/{name}", "\n".join(body).rstrip("\n") + "\n"))
    return cases


def run(shell, script, path, work):
    d = tempfile.mkdtemp(dir=work)
    env = {"PATH": path, "HOME": d, "LC_ALL": "C", "TZ": "UTC0",
           "ASAN_OPTIONS": "detect_leaks=0"}
    with open(d + ".sh", "w") as f:
        f.write(script)
    try:
        p = subprocess.run([shell, d + ".sh"], cwd=d, env=env, stdin=subprocess.DEVNULL,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)
        return p.stdout, p.returncode, p.stderr
    except subprocess.TimeoutExpired:
        return b"", "timeout", b""


def expected_outputs(cases, work):
    """What dash and the host tools print: [(name, script, stdout, status)]."""
    out = []
    for name, script in cases:
        stdout, status, _ = run("/usr/bin/dash", script, "/usr/bin:/bin", work)
        out.append((name, script, stdout, status))
    return out


def main():
    hbin = os.path.abspath(sys.argv[1])
    only = sys.argv[2:]
    os.umask(0o022)             # there is none in the system: files get 644
    work = tempfile.mkdtemp(prefix="n2duser")
    failed = []
    try:
        # our sh is also /bin/sh for the cases: put a `sh` first in PATH
        cases = [c for c in load_cases() if not only or any(o in c[0] for o in only)]
        for name, script, want, status in expected_outputs(cases, work):
            got, gstatus, err = run(f"{hbin}/sh", script.replace("#!/bin/sh", f"#!{hbin}/sh"),
                                    hbin, work)     # no host tools: a missing one of ours must show
            sanitizer = b"Sanitizer" in err or b"runtime error:" in err
            if got != want or gstatus != status or sanitizer:
                failed.append(name)
                print(f"FAIL {name}: status {gstatus} (want {status})")
                if got != want:
                    a, b = want.decode("latin-1").split("\n"), got.decode("latin-1").split("\n")
                    i = next((k for k in range(min(len(a), len(b))) if a[k] != b[k]), min(len(a), len(b)))
                    print(f"   first difference at line {i + 1}: want {a[i:i + 4]} got {b[i:i + 4]}")
                if err:
                    print("   stderr:", err.decode("latin-1")[-600 if sanitizer else -200:])
        print(f"user host tests: {len(cases) - len(failed)} passed, {len(failed)} failed")
    finally:
        shutil.rmtree(work)
    unit = os.path.join(HERE, "unit.py")
    status = 1 if failed else 0
    if os.path.exists(unit) and not only:
        status |= subprocess.run([sys.executable, unit, hbin]).returncode
    sys.exit(status)


if __name__ == "__main__":
    main()
