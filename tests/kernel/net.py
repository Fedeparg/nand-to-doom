#!/usr/bin/env python3
"""Network tests of the running system: net.py [--local] [--gateway] [--host] OUTDIR

--local    nettest over loopback, on QEMU or whatever N2D_MACHINE says (see run.py)
--gateway  our emulator (N2D_EMU=path) with --net: DHCP, ping, DNS and the built-in
           HTTP server; also in deterministic mode, twice, with the same output
--host     through the gateway to TCP and UDP echo servers on this host, their ports named with
           --net-host; and that nothing gets there, nor to the LAN, without that
OUTDIR holds kernel.elf. TEST_LOG as in run.py."""
import errno, os, re, socket, sys, tempfile, threading
from run import Machine, check, results, tap


def session(name, m, command):
    ok = m.expect("$ ")
    m.send(command + "; poweroff\n")
    code = m.finish()
    judge(name, m, code, ok)


def judge(name, m, code, extra=True):
    good, bad, plan = tap(m.text())
    check(name, extra and code == 0 and not bad and plan == len(good) and plan, m,
          f"({len(good)} ok, {len(bad)} not ok, plan {plan}, exit {code}; "
          + ", ".join(re.findall(r"^# (\d.*)$", m.text(), re.M)) + ")")


def emulator(out, *options):
    return [os.environ["N2D_EMU"], "--kernel", f"{out}/kernel.elf", *options]


def gateway(out):
    session("net-gateway", Machine("", 120, emulator(out, "--net", "--fast")), "nettest gateway")
    with tempfile.NamedTemporaryFile("w", suffix=".events") as f:
        f.write("60000000 text nettest gateway; poweroff\\n\n")
        f.flush()
        logs = []
        for _ in range(2):
            m = Machine("", 120, emulator(out, "--net", "--deterministic", "--fast", "--events", f.name))
            code = m.finish()
            logs.append(m.log)
        judge("net-deterministic", m, code, logs[0] == logs[1])


def echo_tcp(c):
    with c:
        while data := c.recv(65536):
            c.sendall(data)


def echo_udp(s):
    while True:
        data, peer = s.recvfrom(4096)
        s.sendto(data, peer)


def host(out):
    t = socket.create_server(("127.0.0.1", 0), backlog=32)
    u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    u.bind(("127.0.0.1", 0))

    accepted = []

    def serve():
        while True:
            c = t.accept()[0]
            accepted.append(c)
            threading.Thread(target=echo_tcp, args=(c,), daemon=True).start()

    threading.Thread(target=serve, daemon=True).start()
    threading.Thread(target=echo_udp, args=(u,), daemon=True).start()
    tcp, udp = t.getsockname()[1], u.getsockname()[1]
    for name, options in (("net-closed", ["--net"]), ("net-closed-port", ["--net-host", str(udp)])):
        m = Machine("", 120, emulator(out, *options))
        ok = m.expect("$ ")
        m.send(f"nettest get 10.0.2.2 {tcp}; nettest get 192.168.1.1; poweroff\n")
        code = m.finish()
        refused = m.text().count(f"(value {-errno.ECONNREFUSED})")
        check(name, ok and code == 0 and refused == 2 and not accepted, m,
              f"({refused} of 2 refused, {len(accepted)} got through, exit {code})")
    opened = ["--net-host", f"{tcp},{udp}"]
    command = f"nettest host {tcp} {udp}"
    session("net-host", Machine("", 120, emulator(out, *opened)), command)
    session("net-host-fast", Machine("", 120, emulator(out, *opened, "--fast")), command)


def main():
    out = sys.argv[-1]
    if "--local" in sys.argv:
        session("net-local", Machine(f"{out}/kernel.elf", 90), "nettest local")
    if "--gateway" in sys.argv:
        gateway(out)
    if "--host" in sys.argv:
        host(out)
    bad = [n for n, ok in results if not ok]
    print(f"network tests: {len(results) - len(bad)} passed, {len(bad)} failed {bad if bad else ''}")
    sys.exit(1 if bad or not results else 0)


if __name__ == "__main__":
    main()
