#!/usr/bin/env python3
"""Run the kernel tests on a machine and judge the output.

  run.py [--boot] [--quick] [--tty] [--shell] [--full] [--panic]
         [--fuzz] [--fuzz-long] [--n2d] OUTDIR

OUTDIR holds kernel.elf, kernel-quick.elf, kernel-full.elf and, for --panic,
kernel-crash.elf. The machine is QEMU unless N2D_MACHINE gives another command;
'{kernel}' in it is replaced by the kernel path. It must connect the UART to
stdin/stdout and exit with the finisher's code. TEST_LOG=dir keeps the UART
logs. Exit status 0 = all passed.

--n2d needs our emulator (N2D_EMU=path) and tests what QEMU lacks: the devices,
the boot ROM (OUTDIR/rom.bin) and the disk (HOSTBIN=dir with mkdisk, FSBIN=dir
with mkfs.n2fs and fsck.n2fs for the file system cases)."""
import os, re, selectors, shlex, shutil, struct, subprocess, sys, tempfile, time

QEMU = ("qemu-system-riscv32 -M virt -cpu rv32,pmp=off,sstc=on -m 128M -bios none -display none "
        "-monitor none -chardev stdio,id=c,signal=off -serial chardev:c -kernel {kernel}")
MACHINE = os.environ.get("N2D_MACHINE", QEMU)


class Machine:
    def __init__(self, kernel, limit, cmd=None):
        cmd = cmd or [a.replace("{kernel}", kernel) for a in shlex.split(MACHINE)]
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


def fuzz(name, m, seed, rounds, where=""):
    """Random system calls (user/mini/fuzz.c); a fixed seed gives the same calls."""
    up = m.expect("$ ")
    if up:
        m.send(f"fuzz {seed} {rounds} {where}; poweroff\n")
    code = m.finish()
    good = [re.search(rf"^ok {i} - {what} # (.*)$", m.text(), re.M) for i, what in ((1, "survived"), (2, "no_leaks"))]
    check(name, up and code == 0 and all(good), m,
          f"({', '.join(g[1].strip() for g in good if g)}, exit {code})")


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
        # only kernel-crash.elf (--panic) crashes on request
        ("echo panic > /dev/kstat; echo refused", "refused\n", None),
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
             ("eof2", "\x04"), ("intr", "\x03"), ("raw", "a\x03\x04\r\x7f"),
             ("flood", ("<" + "x" * 37 + ">\n") * 160 + "\x03")]
    # In real time: with --fast the 20 seconds that ttytest waits for the flood are over at once,
    # before a busy host has typed it.
    kernel = f"{out_dir}/kernel.elf"
    m = Machine(kernel, 60, [a.replace("{kernel}", kernel) for a in shlex.split(MACHINE) if a != "--fast"])
    ok = m.expect("$ ")
    m.send("ttytest\n")
    for name, text in steps:
        ok = ok and m.expect(f"READY {name}\r\n")
        if name == "intr":      # a ^C that comes before the read leaves nothing to interrupt
            time.sleep(0.2)
        m.send(text)
    ok = ok and m.expect("1..12") and m.expect("$ ")
    m.send("poweroff\n")
    code = m.finish()
    good, bad, plan = tap(m.text())
    check("tty", ok and code == 0 and not bad and len(good) == plan, m, f"({len(good)} ok, {len(bad)} not ok, exit {code})")


def panics(out_dir):
    for word, want, codes in (("panic", "kernel panic: requested", 101), ("fault", "exception in kernel mode", 101),
                              ("overflow", "kernel stack overflow", 103)):
        m = Machine(f"{out_dir}/kernel-crash.elf", 30)
        m.expect("$ ")
        m.send(f"echo {word} > /dev/kstat\n")
        code = m.finish()
        check(f"panic-{word}", want in m.text() and "sp f0" in m.text() and code == codes, m, f"(exit {code})")


def judge_suite(name, m, extra=True):
    code = m.finish()
    ok, bad, plan = tap(m.text())
    check(name, extra and code == 0 and not bad and plan == len(ok), m,
          f"({len(ok)} ok, {len(bad)} not ok, plan {plan}, exit {code})")


def elf(segments, entry=0x80000000):
    """A kernel file with these (paddr, filesz, memsz) segments, all backed by zeros."""
    head = struct.pack("<16sHHIIIIIHHHHHH", b"\x7fELF\1\1\1", 2, 243, 1, entry, 52, 0, 0, 52, 32, len(segments), 0, 0, 0)
    table = b"".join(struct.pack("<8I", 1, 512, a, a, f, m, 7, 4) for a, f, m in segments)
    return (head + table).ljust(1024, b"\0")


def hostile_disk(path):
    """Damage a file system made from hostile_tree as only a malicious image would be."""
    with open(path, "rb") as f:
        disk = bytearray(f.read())
    start = struct.unpack_from("<I", disk, 16)[0] * 512
    data = start + struct.unpack_from("<I", disk, start + 56)[0] * 4096     # not the copies in the journal

    def slot(name):
        """The directory entry (offset of its slot, inode) with this unique name."""
        for page in range(data, len(disk) - 4095, 4096):
            if disk[page:page + 4] != b"N2DB":
                continue
            for i in range(struct.unpack_from("<H", disk, page + 4)[0]):
                at = page + 16 + 12 * i
                ino, _, off, n, _ = struct.unpack_from("<IIHBB", disk, at)
                if ino and disk[page + off:page + off + n] == name:
                    return at, ino
        raise KeyError(name)

    struct.pack_into("<I", disk, slot(b"self")[0], slot(b"a")[1])
    struct.pack_into("<I", disk, slot(b"up")[0], 1)
    with open(path, "wb") as f:
        f.write(disk)


def n2d(out_dir):
    build = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../build")
    emu, host = os.environ["N2D_EMU"], os.environ.get("HOSTBIN", f"{build}/host/bin")
    fsbin = os.environ.get("FSBIN", f"{build}/fs/bin")
    base = [emu, "--fast"]
    kernel, rom = f"{out_dir}/kernel.elf", f"{out_dir}/rom.bin"
    tmp = tempfile.mkdtemp(prefix="n2dtest")

    def image(name, *args):
        path = os.path.join(tmp, name)
        subprocess.run([f"{host}/mkdisk", *args, "-s", "16", "-o", path], check=True)
        return path

    try:
        # Kernel preloaded, no disk, no ROM
        judge_suite("n2d-suite-quick", Machine("", 200, base + ["--kernel", f"{out_dir}/kernel-quick.elf"]))
        # ROM and disk; the file system region is not formatted
        disk = image("plain.img", "-k", f"{out_dir}/kernel-quick.elf")
        judge_suite("n2d-rom-boot", Machine("", 200, base + ["--rom", rom, "--disk", disk]))
        # ROM without a usable disk: falls back to RAM
        m = Machine("", 60, base + ["--rom", rom, "--kernel", kernel])
        up = m.expect("$ ")
        m.send("poweroff\n")
        code = m.finish()
        check("n2d-rom-fallback", up and code == 0, m, f"(exit {code})")
        # Damaged kernel images: the ROM says so and falls back to RAM as well
        ram_end = 0x80000000 + (128 << 20)
        damaged = {
            "stack": elf([(0x80000000, 16, 16), (ram_end - 0x8000, 0, 0x10000)]),
            "end": elf([(ram_end - 4, 0, 0xfffffff0)]),
            "size": elf([(0x80000000, 0x7ffffff0, 0x7ffffff0)]),
            "entry": elf([(0x81000000, 16, 16)], entry=0x81000002),
        }
        for what, data in damaged.items():
            path = os.path.join(tmp, "damaged.elf")
            with open(path, "wb") as f:
                f.write(data)
            m = Machine("", 60, base + ["--rom", rom, "--disk", image("damaged.img", "-k", path), "--kernel", kernel])
            up = m.expect("rom: bad kernel image") and m.expect("$ ")
            if up:
                m.send("poweroff\n")
            code = m.finish()
            check(f"n2d-rom-damaged-{what}", up and code == 0, m, f"(exit {code})")
        # More RAM than the kernel's address space has room for
        m = Machine("", 60, base + ["--ram", "1088", "--kernel", kernel])
        up = m.expect("$ ")
        if up:
            m.send("hello; poweroff\n")
        code = m.finish()
        free = re.search(r"paging on, (\d+) KiB free", m.text())
        check("n2d-ram-1088", up and "Hello from user mode" in m.text() and free and int(free[1]) < 1 << 20 and code == 0,
              m, f"({free and free[1]} KiB free, exit {code})")
        # Input events at fixed times
        script = os.path.join(tmp, "events")
        with open(script, "w") as f:
            f.write("60000000 text intest\\n\n+30000000 down 4\n+1000 up 4\n+1000 move 5 -3\n+0 button 1 1\n"
                    "+0 wheel -1\n+5000000 down 41\n+1000 up 41\n+20000000 text poweroff\\n\n")
        m = Machine("", 60, base + ["--deterministic", "--events", script, "--kernel", kernel])
        code = m.finish()
        got = re.findall(r"^event ([0-9a-f]{8})$", m.text(), re.M)
        want = ["01000004", "02000004", "03005ffd", "04000101", "050000ff", "01000029", "02000029"]
        check("n2d-input", got == want and "read again: -11" in m.text() and code == 0, m, f"({got}, exit {code})")
        if not os.path.exists(f"{fsbin}/mkfs.n2fs"):
            print("SKIP n2d-fs-*: no mkfs.n2fs in", fsbin)
            return
        # initrd root, disk on /mnt: files survive a power cycle
        disk = image("mnt.img", "-k", kernel)
        subprocess.run([f"{fsbin}/mkfs.n2fs", disk], check=True, stdout=subprocess.DEVNULL)
        cmd = base + ["--rom", rom, "--disk", disk]
        m = Machine("", 60, cmd)
        ok = m.expect("disk on /mnt") and m.expect("$ ")
        m.send("ktest mnt; echo kept > /mnt/file; cat /etc/motd >> /mnt/file; poweroff\n")
        ok = m.finish() == 0 and ok and "ok 1 - mnt" in m.text() and "# 0 failed" in m.text()
        m = Machine("", 60, cmd)
        ok = m.expect("$ ") and ok
        m.send("cat /mnt/file; poweroff\n")
        ok = m.finish() == 0 and ok and "kept\nWelcome to N2D.\n" in m.text()
        ok = subprocess.run([f"{fsbin}/fsck.n2fs", disk], stdout=subprocess.DEVNULL).returncode == 0 and ok
        check("n2d-fs-persistence", ok, m)
        fuzz("n2d-fs-fuzz", Machine("", 120, cmd), 1, 40, "/mnt")
        r = subprocess.run([f"{fsbin}/fsck.n2fs", disk], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        check("n2d-fs-fuzz-fsck", r.returncode == 0, None, r.stdout.decode()[-300:] if r.returncode else "")
        # A malicious file system: errors, but no hang and no panic
        tree = os.path.join(tmp, "hostile")
        for d in ("a/self", "a/up", "a/d"):
            os.makedirs(os.path.join(tree, "hostile", d))
        disk = image("hostile.img", "-k", kernel)
        subprocess.run([f"{fsbin}/mkfs.n2fs", "-d", tree, disk], check=True, stdout=subprocess.DEVNULL)
        hostile_disk(disk)
        m = Machine("", 60, base + ["--rom", rom, "--disk", disk])
        up = m.expect("disk on /mnt") and m.expect("$ ")
        m.send("ktest hostile; poweroff\n")
        code = m.finish()
        check("n2d-fs-hostile", up and code == 0 and "ok 1 - hostile" in m.text() and "# 0 failed" in m.text(),
              m, f"(exit {code})")
        # Everything on disk: root = n2fs, the whole suite on it
        tree = os.path.join(tmp, "tree")
        for d in ("bin", "etc", "home", "tmp"):
            os.makedirs(os.path.join(tree, d))
        here = os.path.dirname(os.path.abspath(__file__))
        for p in "init sh echo cat ls hello ktest ttytest intest".split():
            shutil.copy(f"{out_dir}/mini/{p}", f"{tree}/bin/{p}")
        shutil.copy(f"{here}/../../kernel/initrd/script.sh", f"{tree}/bin/script")
        shutil.copy(f"{here}/../../kernel/initrd/motd", f"{tree}/etc/motd")
        os.chmod(f"{tree}/bin/script", 0o755)
        os.chmod(f"{tree}/etc/motd", 0o644)
        with open(f"{tree}/etc/autorun", "w") as f:
            f.write("/bin/ktest quick\n")
        disk = image("root.img", "-k", kernel)
        subprocess.run([f"{fsbin}/mkfs.n2fs", "-d", tree, disk], check=True, stdout=subprocess.DEVNULL)
        m = Machine("", 300, base + ["--rom", rom, "--disk", disk])
        judge_suite("n2d-fs-root-suite", m, m.expect("root: disk"))
        r = subprocess.run([f"{fsbin}/fsck.n2fs", disk], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        check("n2d-fs-fsck-after", r.returncode == 0, None, r.stdout.decode()[-300:] if r.returncode else "")
    finally:
        shutil.rmtree(tmp)


def main():
    flags = [a for a in sys.argv[1:] if a.startswith("--")]
    dirs = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(dirs) != 1:
        sys.exit(__doc__)
    out = dirs[0]
    for f in flags:
        {"--boot": lambda: boot(out), "--quick": lambda: suite(out, "quick", 90), "--tty": lambda: tty(out),
         "--shell": lambda: shell(out), "--full": lambda: suite(out, "full", 400), "--panic": lambda: panics(out),
         "--fuzz": lambda: fuzz("fuzz", Machine(f"{out}/kernel.elf", 60), 1, 10),
         "--fuzz-long": lambda: fuzz("fuzz-long", Machine(f"{out}/kernel.elf", 500), 1000, 250),
         "--n2d": lambda: n2d(out)}[f]()
    bad = [n for n, ok in results if not ok]
    print(f"kernel tests: {len(results) - len(bad)} passed, {len(bad)} failed {bad if bad else ''}")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
