#!/usr/bin/env python3
"""n2net against the Linux kernel's TCP/IP over a TAP interface: interop.py PATH/TO/tap
Needs root in a disposable network namespace (test/tap_docker)."""
import fcntl, hashlib, os, socket, struct, subprocess, sys, threading, time

TAP = sys.argv[1]
KERNEL, STACK = "10.9.0.1", "10.9.0.2"
results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(("PASS " if ok else "FAIL ") + name, detail, flush=True)


def make_tap():
    fd = os.open("/dev/net/tun", os.O_RDWR)
    fcntl.ioctl(fd, 0x400454CA, struct.pack("16sH22x", b"tap0", 0x1002))    # TUNSETIFF, TAP | NO_PI
    s = socket.socket()
    req = lambda ip: struct.pack("16sHH4s16x", b"tap0", socket.AF_INET, 0, socket.inet_aton(ip))
    fcntl.ioctl(s, 0x8916, req(KERNEL))                                     # SIOCSIFADDR
    fcntl.ioctl(s, 0x891C, req("255.255.255.0"))                            # SIOCSIFNETMASK
    fcntl.ioctl(s, 0x8914, struct.pack("16sH22x", b"tap0", 0x1043))         # UP | RUNNING | BROADCAST | MULTICAST
    os.set_inheritable(fd, True)
    return fd


def set_mtu(n):
    fcntl.ioctl(socket.socket(), 0x8922, struct.pack("16si20x", b"tap0", n))   # SIOCSIFMTU


def snmp(field):
    head, values = [l.split() for l in open("/proc/net/snmp") if l.startswith("Ip:")]
    return int(values[head.index(field)])


def pattern(n):
    # byte i = ((i * 2654435761) mod 2^32) >> 23, truncated to 8 bits
    out = bytearray(n)
    v = 0
    for i in range(n):
        out[i] = (v >> 23) & 255
        v = (v + 2654435761) & 0xFFFFFFFF
    return bytes(out)


fd = make_tap()


class Stack:
    def __init__(self, loss, *services):
        self.p = subprocess.Popen([TAP, str(fd), str(loss), *map(str, services)], stdout=subprocess.PIPE,
                                  text=True, pass_fds=[fd])
        assert self.p.stdout.readline() == "ready\n"

    def output(self, timeout=120):
        """Client mode: runs to the end."""
        out, _ = self.p.communicate(timeout=timeout)
        return out, self.p.returncode

    def stop(self):
        alive = self.p.poll() is None
        self.p.terminate()
        out = self.p.communicate()[0]
        return alive, out


def connect(port):
    s = socket.create_connection((STACK, port), timeout=60)
    s.settimeout(60)
    return s


def read_all(s):
    out = bytearray()
    while True:
        b = s.recv(65536)
        if not b:
            return bytes(out)
        out += b


def checksum16(b):
    if len(b) % 2:
        b += b"\0"
    t = sum(struct.unpack(f">{len(b) // 2}H", b))
    while t >> 16:
        t = (t & 0xFFFF) + (t >> 16)
    return ~t & 0xFFFF


def ping(size):
    """Of more than 1472 bytes, which the kernel sends in fragments, only that many come back."""
    s = socket.socket(socket.AF_INET, socket.SOCK_RAW, socket.IPPROTO_ICMP)
    s.settimeout(3)
    body = os.urandom(size)
    head = struct.pack(">BBHHH", 8, 0, 0, 0x4E32, size & 0xFFFF)
    s.sendto(struct.pack(">BBHHH", 8, 0, checksum16(head + body), 0x4E32, size & 0xFFFF) + body, (STACK, 0))
    try:
        while True:
            p, a = s.recvfrom(4096)
            if a[0] == STACK and p[20] == 0:
                return p[28:] == body[:1472]
    except socket.timeout:
        return False


class Incomplete:
    """The first fragment of a datagram whose rest never comes: Time Exceeded, a minute later."""

    def __init__(self):
        self.icmp = socket.socket(socket.AF_INET, socket.SOCK_RAW, socket.IPPROTO_ICMP)
        self.packet = struct.pack(">BBHHHBBH4s4s", 0x45, 0, 20 + 80, 0x4E33, 0x2000, 64, 17, 0,
                                  socket.inet_aton(KERNEL), socket.inet_aton(STACK)) + bytes(range(80))
        raw = socket.socket(socket.AF_INET, socket.SOCK_RAW, socket.IPPROTO_RAW)
        raw.sendto(self.packet, (STACK, 0))
        self.sent = time.time()

    def answer(self):
        """Seconds until it came, or None; and nothing but it."""
        found = None
        while (left := self.sent + 65 - time.time()) > 0:
            self.icmp.settimeout(left)
            try:
                p = self.icmp.recv(4096)
            except socket.timeout:
                break
            if p[20] == 11:
                if found or p[21] != 1 or p[32:34] != b"\x4e\x33" or p[48:] != self.packet[20:28]:
                    return None
                found = time.time() - self.sent
        return found


def fragments():
    st = Stack(0, "udpsum", 5)
    late = Incomplete()
    u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    u.settimeout(5)
    u.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 1 << 20)
    u.setsockopt(socket.IPPROTO_IP, 10, 0)                                      # IP_MTU_DISCOVER: do fragment
    for mtu in (1500, 576):
        set_mtu(mtu)
        before, ok = snmp("FragCreates"), True
        for n in (1473, 4000, 8192, 30000, 65507):
            m = os.urandom(n)
            u.sendto(m, (STACK, 5))
            try:
                ok = ok and u.recv(100) == f"{n} {sum(m)}".encode()
            except socket.timeout:
                ok = False
        made = snmp("FragCreates") - before
        check(f"UDP up to 65507 bytes from the kernel, MTU {mtu}", ok and made > 70, f"({made} fragments)")
    set_mtu(1500)
    before = snmp("FragCreates")
    ok = all(ping(n) for n in (1473, 4000, 20000, 65507))
    check("kernel pings n2net in fragments", ok and snmp("FragCreates") - before > 60)
    t = late.answer()
    check("Time Exceeded for what never became whole", t is not None and 59 < t < 63, f"({t and round(t, 1)} s)")
    alive, out = st.stop()
    check("alive after the fragments", alive, out.strip()[-200:])


def servers(loss, size):
    tag = f"loss={loss / 10}%"
    data = pattern(size)
    st = Stack(loss, "echo", 7, "source", 19, size, "sink", 9, "udpecho", 7)
    if loss == 0:
        check("kernel pings n2net", all(ping(n) for n in (0, 1, 56, 1001, 1472)))
        u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        u.settimeout(3)
        ok = True
        for n in (0, 1, 2, 500, 1471, 1472):
            m = os.urandom(n)
            u.sendto(m, (STACK, 7))
            ok = ok and u.recvfrom(2000) == (m, (STACK, 7))
        check("UDP echo by n2net", ok)
        c = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        c.settimeout(3)
        c.connect((STACK, 4444))
        c.send(b"x")
        try:
            c.recv(1)
            ok = False
        except ConnectionRefusedError:
            ok = True
        check("ICMP port unreachable reaches the kernel's socket", ok)
        try:
            connect(4444)
            ok = False
        except ConnectionRefusedError:
            ok = True
        check("connection refused by n2net", ok)
    t = time.time()
    s = connect(19)
    s.shutdown(socket.SHUT_WR)
    got = read_all(s)
    s.close()
    check(f"n2net sends {size} bytes, {tag}", got == data, f"({time.time() - t:.1f} s)")
    t = time.time()
    s = connect(9)
    s.sendall(data)
    s.shutdown(socket.SHUT_WR)
    check(f"n2net receives {size} bytes, {tag}", read_all(s) == f"{size} ok\n".encode(), f"({time.time() - t:.1f} s)")
    s.close()
    t = time.time()
    digest, out = [], []

    def one(k):
        s = connect(7)
        d = os.urandom(200000 + k)
        w = threading.Thread(target=lambda: (s.sendall(d), s.shutdown(socket.SHUT_WR)))
        w.start()
        out.append(read_all(s) == d)
        w.join()
        s.close()

    ts = [threading.Thread(target=one, args=(k,)) for k in range(8)]
    [x.start() for x in ts]
    [x.join() for x in ts]
    check(f"8 echo connections at once, both ways, {tag}", out == [True] * 8, f"({time.time() - t:.1f} s)")
    ok = True
    for _ in range(100 if loss == 0 else 10):
        s = connect(7)
        s.sendall(b"short")
        s.shutdown(socket.SHUT_WR)
        ok = ok and read_all(s) == b"short"
        s.close()
    check(f"short connections in a row, {tag}", ok)
    s = connect(7)                      # the kernel aborts: RST
    s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    s.sendall(b"abc")
    s.close()
    s = connect(7)
    s.sendall(b"still there")
    s.shutdown(socket.SHUT_WR)
    check(f"alive after a reset, {tag}", read_all(s) == b"still there")
    # a reader that sleeps: n2net must probe the closed window, then resume
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
    s.settimeout(60)
    s.connect((STACK, 19))
    time.sleep(3)
    s.shutdown(socket.SHUT_WR)
    check(f"slow reader, {tag}", read_all(s) == data)
    s.close()
    alive, out = st.stop()
    check(f"server side clean, {tag}", alive and "bad" not in out, out.strip()[-200:])


def clients(loss, size):
    tag = f"loss={loss / 10}%"
    data = pattern(size)
    got = []
    src, dst, udp = socket.socket(), socket.socket(), socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    for s in (src, dst, udp):
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        s.settimeout(60)
        s.bind((KERNEL, 0))
    src.listen()
    dst.listen()
    ports = [s.getsockname()[1] for s in (src, dst, udp)]

    def serve_src():
        c, _ = src.accept()
        c.sendall(data)
        c.close()

    def serve_dst():
        c, _ = dst.accept()
        got.append(read_all(c))
        c.close()

    def serve_udp():
        m, a = udp.recvfrom(2000)
        udp.sendto(m[::-1], a)

    ts = [threading.Thread(target=f, daemon=True) for f in (serve_src, serve_dst, serve_udp)]
    [t.start() for t in ts]
    args = ["get", ports[0], "put", ports[1], size]
    if loss == 0:
        args += ["ping", "udpask", ports[2], "olleh", "refused", 1]
    out, code = Stack(loss, *args).output()
    [t.join(5) for t in ts[:2]]
    check(f"n2net connects, reads {size} bytes, {tag}", f"get {size} ok\n" in out, repr(out))
    check(f"n2net connects, writes {size} bytes, {tag}", got == [data] and "put done\n" in out)
    if loss == 0:
        check("n2net pings the kernel", "ping ok\n" in out)
        check("n2net asks over UDP", "udpask hello\n" in out)
        check("n2net is refused by the kernel", "refused -111\n" in out)
    check(f"client exits cleanly (ASan, leaks), {tag}", code == 0, f"exit {code}")


fragments()
for loss, size in ((0, 8 << 20), (10, 2 << 20), (50, 1 << 20)):
    servers(loss, size)
    clients(loss, size)
print(f"interop: {sum(results)} passed, {results.count(False)} failed")
sys.exit(0 if all(results) else 1)
