#!/usr/bin/env python3
"""In-system tests of the userland on our kernel: target.py KERNELDIR ROOTFS [filter...]

KERNELDIR holds kernel.elf and rom.bin, ROOTFS is the staging tree. Each run
boots n2d-emu (N2D_EMU) from a disk image whose n2fs file system is ROOTFS, so
init and every program come from the disk.

  cases    one boot in batch mode (/etc/autorun): every cases/*.t script, whose
           expected output dash and the host tools compute, and the blocks of
           target.t, whose expected output is written there
  console  one boot on the console: rc, the shell, line editing, completion,
           history, ^C, the pager, make on the sample project, poweroff

HOSTBIN (mkdisk) and FSBIN (mkfs.n2fs, fsck.n2fs) default to build/.
TEST_LOG=dir keeps the UART logs."""
import os
import re
import selectors
import shutil
import subprocess
import sys
import tempfile
import time

import host

BUILD = os.path.join(host.HERE, "../../build")
EMU = os.environ.get("N2D_EMU", os.path.join(host.HERE, "../../target/release/n2d-emu"))
HOSTBIN = os.environ.get("HOSTBIN", f"{BUILD}/host/bin")
FSBIN = os.environ.get("FSBIN", f"{BUILD}/fs/bin")
MAX_INSTR = 20_000_000_000

# Runs the cases of /t in the guest; each gets a fresh directory and HOME.
AUTORUN = r"""export PATH=/bin:/usr/bin LC_ALL=C TZ=UTC0
mkdir -p /tmp/t
n=0
for f in /t/*.sh; do
    b=${f%.sh}
    n=$((n + 1))
    mkdir /tmp/t/$n
    cd /tmp/t/$n
    echo "# run $(cat $b.name)"
    HOME=/tmp/t/$n sh $f </dev/null >/tmp/out 2>/tmp/err
    s=$?
    cd /
    if cmp -s /tmp/out $b.out && [ $s = $(cat $b.status) ]; then
        echo "ok $n - $(cat $b.name)"
    else
        echo "not ok $n - $(cat $b.name)"
        echo "# status $s, wanted $(cat $b.status)"
        echo "# stderr:"; tail -n 5 /tmp/err
        echo "# diff wanted got:"; diff $b.out /tmp/out | head -n 12
        echo "# end"
    fi
done
echo "1..$n"
"""


class Machine:
    def __init__(self, disk, rom, limit):
        cmd = [EMU, "--fast", "--max-instr", str(MAX_INSTR), "--rom", rom, "--disk", disk]
        self.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT)
        self.deadline = time.time() + limit
        self.log = b""
        self.mark = 0
        self.sel = selectors.DefaultSelector()
        self.sel.register(self.p.stdout, selectors.EVENT_READ)

    def pump(self, wait=None):
        left = self.deadline - time.time()
        if wait is not None:
            left = min(left, wait)
        if left <= 0 or not self.sel.select(left):
            return False
        data = os.read(self.p.stdout.fileno(), 65536)
        self.log += data
        return bool(data)

    def expect(self, text, wait=20):
        """Consume output up to text; False if it does not come."""
        want = text.encode("latin-1")
        end = min(self.deadline, time.time() + wait)
        while True:
            at = self.log.find(want, self.mark)
            if at >= 0:
                self.mark = at + len(want)
                return True
            if not self.pump(end - time.time()) and (time.time() >= end or self.p.poll() is not None):
                return False

    def send(self, text):
        self.p.stdin.write(text.encode("latin-1"))
        self.p.stdin.flush()

    def finish(self):
        while self.pump():
            pass
        try:
            code = self.p.wait(max(0.1, self.deadline - time.time()))
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait()
            code = "timeout"
        return code

    def close(self):
        if self.p.poll() is None:
            self.p.kill()
            self.p.wait()

    def text(self):
        return self.log.decode("latin-1").replace("\r", "")


def keep(name, machine):
    logdir = os.environ.get("TEST_LOG")
    if logdir:
        os.makedirs(logdir, exist_ok=True)
        with open(os.path.join(logdir, name + ".log"), "wb") as f:
            f.write(machine.log)


def make_image(work, name, kernel_dir, tree):
    disk = os.path.join(work, name)
    subprocess.run([f"{HOSTBIN}/mkdisk", "-k", f"{kernel_dir}/kernel.elf", "-s", "64", "-o", disk],
                   check=True)
    subprocess.run([f"{FSBIN}/mkfs.n2fs", "-d", tree, disk], check=True, stdout=subprocess.DEVNULL)
    return disk


def fsck(disk):
    return subprocess.run([f"{FSBIN}/fsck.n2fs", disk], stdout=subprocess.DEVNULL).returncode == 0


def target_cases():
    """Blocks of target.t: '#### name', a script, '---- output', its output."""
    cases, name, part = [], None, None
    for line in open(os.path.join(host.HERE, "target.t")).read().rstrip("\n").split("\n"):
        if line.startswith("#### "):
            name, part = line[5:].strip(), 0
            cases.append([f"target/{name}", "", b"", 0])
        elif line.startswith("---- output"):
            part = 1
            cases[-1][3] = int(line[11:] or 0)
        elif part == 0:
            cases[-1][1] += line + "\n"
        elif part == 1:
            cases[-1][2] += (line + "\n").encode()
    return cases


def batch(work, kernel_dir, rootfs, only):
    cases = [c for c in host.load_cases() if not only or any(o in c[0] for o in only)]
    cases = [list(c) for c in host.expected_outputs(cases, work)]
    cases += [c for c in target_cases() if not only or any(o in c[0] for o in only)]
    tree = os.path.join(work, "batch")
    shutil.copytree(rootfs, tree)
    os.makedirs(f"{tree}/t")
    for i, (name, script, stdout, status) in enumerate(cases):
        base = f"{tree}/t/{i + 1:04d}"
        for ext, data in (("sh", script.encode()), ("out", stdout),
                          ("status", f"{status}\n".encode()), ("name", f"{name}\n".encode())):
            with open(f"{base}.{ext}", "wb") as f:
                f.write(data)
    with open(f"{tree}/etc/autorun", "w") as f:
        f.write(AUTORUN)
    disk = make_image(work, "batch.img", kernel_dir, tree)
    m = Machine(disk, f"{kernel_dir}/rom.bin", 600)
    code = m.finish()
    keep("batch", m)
    out = m.text()
    ok = re.findall(r"^ok \d+ - (\S+)$", out, re.M)
    bad = re.findall(r"^not ok \d+ - (\S+)$", out, re.M)
    for block in re.findall(r"^not ok .*?^# end$", out, re.M | re.S):
        print(block)
    good = code == 0 and not bad and len(ok) == len(cases) and fsck(disk)
    print(f"user target cases: {len(ok)} ok, {len(bad)} not ok of {len(cases)}, exit {code}")
    if not good and not bad:
        print("---- last output ----\n" + out[-3000:])
    return good


# (what it shows, keys sent, texts that must then appear in this order)
CONSOLE = [
    ("run", "echo $((6*7))x\r", ["42x\r\n"]),
    ("path", "cd /tmp; pwd\r", ["/tmp\r\n", "/tmp $ "]),
    # ^A to the start, insert; ^E to the end, append
    ("ctrl-a-e", "cho a$((1+1))\x01e\x05b\r", ["a2b\r\n"]),
    # left arrow twice, insert in the middle
    ("arrows", "echo m$((2))n\x1b[Dz\r", ["m2zn\r\n"]),
    ("ctrl-u", "garbage\x15echo u$((3))\r", ["u3\r\n"]),
    ("ctrl-k", "echo k$((4))XXX\x1b[D\x1b[D\x1b[D\x0b\r", ["k4\r\n"]),
    ("backspace", "echo b$((5))q\x7f\r", ["b5\r\n"]),
    # characters of several bytes (the strings here are bytes): erase, move, insert in the middle
    ("utf8-backspace", "echo \xc3\xb1\xe2\x82\xac\x7f\x7fv$((6))\r", ["\nv6\r\n"]),
    ("utf8-arrows", "echo $((7))\xc3\xa1\xc3\xa9\x1b[D\x1b[D\xc3\xb1\x1b[C\x1b[3~\r", ["\n7\xc3\xb1\xc3\xa1\r\n"]),
    ("utf8-ls", "mkdir L; cd L; touch \xc3\xb1\xc3\xb1 abc zz; ls; cd ..; rm -r L\r", ["\nabc   zz    \xc3\xb1\xc3\xb1\r\n"]),
    ("history-up", "echo h$((8))\r", ["h8\r\n", "$ "]),
    ("history-again", "\x1b[A\r", ["h8\r\n"]),
    ("tab-command", "mount-i\t\r", ["/ "]),
    ("tab-path", "cat /etc/mo\t\r", ["Welcome to N2D."]),
    ("tab-dir", "cat /ho\thel\t\r", ["name=${1:-"]),
    ("continuation", "if true; then\r", ["> "]),
    ("continuation-end", "echo c$((9)); fi\r", ["c9\r\n"]),
    ("alias", "ll /etc/motd\r", ["/etc/motd\r\n"]),
]


def console(work, kernel_dir, rootfs):
    disk = make_image(work, "console.img", kernel_dir, rootfs)
    m = Machine(disk, f"{kernel_dir}/rom.bin", 120)
    results = []

    def check(name, ok):
        results.append(ok)
        print(f"{'ok' if ok else 'not ok'} - console/{name}")
        if not ok:
            print("   last output:", repr(m.log[-400:]))

    check("boot-rc", m.expect("Welcome to N2D.") and m.expect("init: starting /bin/sh")
          and m.expect("/home $ "))
    for name, keys, wanted in CONSOLE:
        m.send(keys)
        good = all([m.expect(w, 10) for w in wanted]) and (
            wanted[-1].endswith("$ ") or wanted[-1] == "> " or m.expect("$ ", 10))
        check(name, good)
        if not good:
            m.send("\x03")             # back to a fresh prompt for the next one
            m.expect("$ ", 3)
    # the kernel's own line editing takes back whole characters too
    m.send("od -An -tx1\r")
    m.expect("-tx1")
    time.sleep(0.3)
    m.send("\xc3\xb1\xe2\x82\xac\x7fz\r\x04")
    check("utf8-cooked", m.expect(" c3 b1 7a 0a", 10) and m.expect("$ ", 10))
    # ^C ends the foreground program and the shell goes on
    m.send("sleep 30\r")
    m.expect("sleep 30")
    time.sleep(0.3)
    m.send("\x03")
    check("interrupt", m.expect("$ ", 10))
    m.send("echo s$?\r")
    check("interrupt-status", m.expect("s130\r\n") and m.expect("$ "))
    m.send("seq 100 | more\r")
    paged = m.expect("More") and "\r\n60\r\n" not in m.text()[-600:]
    m.send("q")
    check("pager", paged and m.expect("$ ", 10))
    m.send("cd /home/build && make && make page; cd\r")
    check("make-sample", m.expect("up to date") and m.expect("$ "))
    m.send("sh /home/hello.sh there; /home/primes.sh 30\r")
    check("samples", m.expect("there") and m.expect("29") and m.expect("$ "))
    # leaving the shell gets a new one
    m.send("exit\r")
    check("respawn", m.expect("init: starting /bin/sh") and m.expect("$ "))
    m.send("echo keep > /home/kept; poweroff\r")
    code = m.finish()
    check("poweroff", code == 0 and "init: powering off" in m.text() and fsck(disk))
    keep("console", m)
    m = Machine(disk, f"{kernel_dir}/rom.bin", 60)
    ok = m.expect("$ ")
    m.send("cat /home/kept; poweroff\r")
    check("persistence", ok and m.expect("\nkeep\r\n") and m.finish() == 0)
    m.close()
    print(f"user console tests: {sum(results)} ok, {len(results) - sum(results)} not ok")
    return all(results)


def main():
    os.umask(0o022)             # as the host suite: the guest has no umask
    kernel_dir, rootfs, only = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3:]
    work = tempfile.mkdtemp(prefix="n2duser")
    try:
        good = batch(work, kernel_dir, rootfs, only)
        if not only or "console" in only:
            good = console(work, kernel_dir, rootfs) and good
    finally:
        shutil.rmtree(work)
    sys.exit(0 if good else 1)


if __name__ == "__main__":
    main()
