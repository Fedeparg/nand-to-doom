#!/usr/bin/env python3
"""The program under test as a child process: a "ready" line, then its output.
Run by itself, this file tests the class (part of `make check`)."""
import subprocess
import sys
import threading
import time


class Child:
    """One thread reads the pipe, and nothing else does. (`readline()` followed by
    `communicate(timeout=...)` lost whatever came in the same read as the first line: it
    stays in the buffer of `stdout`, and communicate reads the file descriptor.)"""

    def __init__(self, args, timeout=60, **popen):
        self.p = subprocess.Popen(args, stdout=subprocess.PIPE, text=True, **popen)
        self.lines = []
        self.ready = threading.Event()
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()
        if not self.ready.wait(timeout) or self.lines[:1] != ["ready\n"]:
            self.p.kill()
            raise RuntimeError(f"{args[0]} did not start: {self.lines}")

    def _read(self):
        for line in self.p.stdout:
            self.lines.append(line)
            self.ready.set()
        self.ready.set()                # the end, if it never said anything

    def _rest(self):
        self.reader.join()
        self.p.stdout.close()
        return "".join(self.lines[1:])

    def output(self, timeout=120):
        """Runs to the end: what it said after "ready", and its exit status."""
        code = self.p.wait(timeout)
        return self._rest(), code

    def stop(self):
        """Whether it was still running, and what it said."""
        alive = self.p.poll() is None
        self.p.terminate()
        self.p.wait()
        return alive, self._rest()


def main():
    say = "import os, sys, time; os.write(1, b'ready\\nfirst\\n'); time.sleep(float(sys.argv[1])); os.write(1, b'last\\n'); "

    def child(pause, end):
        return Child([sys.executable, "-c", say + end, str(pause)])

    # "first" comes in the same write as "ready", as happens when the peer is quick
    for pause in (0, 0.2):
        got = child(pause, "sys.exit(3)").output()
        assert got == ("first\nlast\n", 3), got
    c = child(0, "sys.exit(0)")
    c.p.wait(10)
    got = c.stop()
    assert got == (False, "first\nlast\n"), got
    c = child(0, "time.sleep(60)")
    try:
        c.output(timeout=1)
        raise AssertionError("no timeout")
    except subprocess.TimeoutExpired:
        pass
    while len(c.lines) < 3:
        time.sleep(0.01)
    got = c.stop()
    assert got == (True, "first\nlast\n"), got
    # more than a pipe holds, while nobody asks for it
    got = Child([sys.executable, "-c", "print('ready'); [print('y' * 99) for _ in range(10000)]"]).output()
    assert got[1] == 0 and len(got[0]) == 1000000, (len(got[0]), got[1])
    for silent in ("pass", "print('no')"):
        try:
            Child([sys.executable, "-c", silent])
            raise AssertionError("not ready, but accepted")
        except RuntimeError:
            pass
    print("child: all passed")


if __name__ == "__main__":
    main()
