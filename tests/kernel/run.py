#!/usr/bin/env python3
"""Run the kernel tests on a machine and judge the output.

  run.py [--boot] [--quick] [--tty] [--shell] [--full] [--panic] OUTDIR

OUTDIR holds kernel.elf, kernel-quick.elf and kernel-full.elf. The machine is
QEMU unless N2D_MACHINE gives another command; '{kernel}' in it is replaced by
the kernel path. It must connect the UART to stdin/stdout and exit with the
finisher's code. TEST_LOG=dir keeps the UART logs. Exit status 0 = all passed."""
import os, re, selectors, shlex, subprocess, sys, time

QEMU = ("qemu-system-riscv32 -M virt -cpu rv32,pmp=off,sstc=on -m 128M -bios none -display none "
        "-monitor none -chardev stdio,id=c,signal=off -serial chardev:c -kernel {kernel}")
MACHINE = os.environ.get("N2D_MACHINE", QEMU)


class Machine:
    def __init__(self, kernel, limit):
        cmd = [a.replace("{kernel}", kernel) for a in shlex.split(MACHINE)]
        self.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.deadline = time.time() + limit
        self.log = b""
        self.mark = 0           # everything before this was consumed by expect()
        self.sel = selectors.DefaultSelector()
        self.sel.register(self.p.stdout, selectors.EVENT_READ)

    def pump(self):
        """Read some output; False at end of output or timeout."""
        left = self.deadline - time.time()
        if left <= 0 or not self.sel.select(left):
            return False
        data = os.read(self.p.stdout.fileno(), 65536)
        self.log += data
        return bool(data)

    def expect(self, text):
        want = text.encode()
        while True:
            at = self.log.find(want, self.mark)
            if at >= 0:
                self.mark = at + len(want)
                return True
            if not self.pump():
                return False

    def send(self, text):
        self.p.stdin.write(text.encode("latin-1"))
        self.p.stdin.flush()

    def finish(self):
        """Wait for power off; returns the exit code or 'timeout'."""
        while self.pump():
            pass
        try:
            code = self.p.wait(max(0.1, self.deadline - time.time()))
        except subprocess.TimeoutExpired:
            code = "timeout"
        self.close()
        return code

    def close(self):
        if self.p.poll() is None:
            self.p.kill()
            self.p.wait()

    def text(self):
        return self.log.decode("latin-1").replace("\r", "")


results = []


def check(name, ok, machine=None, detail=""):
    results.append((name, ok))
    print(f"{'PASS' if ok else 'FAIL'} {name} {detail}", flush=True)
    logdir = os.environ.get("TEST_LOG")
    if machine and logdir:
        os.makedirs(logdir, exist_ok=True)
        with open(os.path.join(logdir, re.sub(r"\W+", "_", name) + ".log"), "wb") as f:
            f.write(machine.log)
    if not ok and machine:
        print("---- last output ----\n" + machine.text()[-3000:] + "\n---------------------", flush=True)


def tap(out):
    """(passed, failed names, plan) of a TAP stream mixed with kernel messages."""
    ok = re.findall(r"^ok (?:\d+ )?- (\S.*?)(?: #.*)?$", out, re.M)
    bad = re.findall(r"^not ok (?:\d+ )?- (\S.*)$", out, re.M)
    plan = re.search(r"^1\.\.(\d+)$", out, re.M)
    return ok, bad, int(plan.group(1)) if plan else None


def suite(out_dir, which, limit):
    start = time.time()
    m = Machine(f"{out_dir}/kernel-{which}.elf", limit)
    code = m.finish()
    ok, bad, plan = tap(m.text())
    good = code == 0 and not bad and plan == len(ok) and plan is not None
    check(f"suite-{which}", good, m,
          f"({len(ok)} ok, {len(bad)} not ok, plan {plan}, exit {code}, {time.time() - start:.0f} s)")
    for b in bad:
        print("   not ok:", b)


def boot(out_dir):
    m = Machine(f"{out_dir}/kernel.elf", 30)
    up = m.expect("init: starting /bin/sh") and m.expect("$ ")
    m.send("poweroff\n")
    code = m.finish()
    check("boot", up and code == 0, m, f"(exit {code})")


def shell(out_dir):
    cases = [
        ("hello world", "Hello from user mode! pid ", None),
        ("echo one two", "one two\n", None),
        ("echo 'a  b' \"c;d\"", "a  b c;d\n", None),
        ("echo x > /tmp/t; echo y >> /tmp/t; cat /tmp/t", "x\ny\n", None),
        ("cat < /etc/motd | cat | cat", "Welcome to N2D.\n", None),
        ("cd /etc; cat motd; cd /", "Welcome to N2D.\n", None),
        ("ls /dev", "c        0 console\n", None),
        ("script", "script ran\n", None),
        ("sh /etc/hello.sh", "hello from a script file\nagain\n", None),
        ("sh -c 'exit 3'; echo done", "done\n", None),
        ("nothing", "sh: nothing: not found\n", None),
        ("cat /nope", "cat: /nope: error 2\n", None),
    ]
    m = Machine(f"{out_dir}/kernel.elf", 60)
    ok = m.expect("$ ")
    for line, want, _ in cases:
        m.send(line + "\n")
        got = m.expect("\n") and m.expect("$ ")
        out = m.log[:m.mark].decode("latin-1").replace("\r", "").rsplit(line + "\n", 1)[-1]
        if not (got and want in out):
            ok = False
            print(f"   shell: {line!r}: wanted {want!r}, got {out!r}")
    # ^C ends the foreground program and returns to the prompt; a background one survives
    m.send("cat\n")
    m.expect("cat\r\n")
    m.send("typed\n")
    ok = m.expect("typed\r\ntyped\r\n") and ok
    m.send("\x03")
    ok = m.expect("^C") and m.expect("$ ") and ok
    m.send("echo alive\n")
    ok = m.expect("alive\r\nalive\r\n$ ") and ok
    m.send("poweroff\n")
    code = m.finish()
    check("shell", ok and code == 0, m, f"({len(cases) + 2} cases, exit {code})")


def tty(out_dir):
    steps = [("line", "hello\n"), ("edit", "bad\x15goox\x7fd\n"), ("partial", "abcdef\n"), ("eof", "xyz\x04"),
             ("eof2", "\x04"), ("intr", "\x03"), ("raw", "a\x03\x04\r\x7f")]
    m = Machine(f"{out_dir}/kernel.elf", 60)
    ok = m.expect("$ ")
    m.send("ttytest\n")
    for name, text in steps:
        ok = ok and m.expect(f"READY {name}\r\n")
        m.send(text)
    ok = ok and m.expect("1..11") and m.expect("$ ")
    m.send("poweroff\n")
    code = m.finish()
    good, bad, plan = tap(m.text())
    check("tty", ok and code == 0 and not bad and len(good) == plan, m, f"({len(good)} ok, {len(bad)} not ok, exit {code})")


def panics(out_dir):
    for word, want, codes in (("panic", "kernel panic: requested", 101), ("fault", "exception in kernel mode", 101),
                              ("overflow", "kernel stack overflow", 103)):
        m = Machine(f"{out_dir}/kernel.elf", 30)
        m.expect("$ ")
        m.send(f"echo {word} > /dev/kstat\n")
        code = m.finish()
        check(f"panic-{word}", want in m.text() and code == codes, m, f"(exit {code})")


def main():
    flags = [a for a in sys.argv[1:] if a.startswith("--")]
    dirs = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(dirs) != 1:
        sys.exit(__doc__)
    out = dirs[0]
    for f in flags:
        {"--boot": lambda: boot(out), "--quick": lambda: suite(out, "quick", 90), "--tty": lambda: tty(out),
         "--shell": lambda: shell(out), "--full": lambda: suite(out, "full", 400), "--panic": lambda: panics(out)}[f]()
    bad = [n for n, ok in results if not ok]
    print(f"kernel tests: {len(results) - len(bad)} passed, {len(bad)} failed {bad if bad else ''}")
    sys.exit(1 if bad else 0)


main()
