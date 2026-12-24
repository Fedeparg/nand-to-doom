"""Drives the desktop built for the host (make -C desktop host): a simulated screen, keyboard and
mouse. Positions of buttons and so on come from the server's own description of the screen."""
import os
import re
import shutil
import signal
import struct
import subprocess
import tempfile
import time

import img

# HID usages of what the US layout types without and with shift
PLAIN = {c: 0x04 + i for i, c in enumerate("abcdefghijklmnopqrstuvwxyz1234567890")}
PLAIN.update({"\n": 0x28, "\t": 0x2b, " ": 0x2c, "-": 0x2d, "=": 0x2e, "[": 0x2f, "]": 0x30, "\\": 0x31,
              ";": 0x33, "'": 0x34, "`": 0x35, ",": 0x36, ".": 0x37, "/": 0x38})
SHIFTED = {c: 0x04 + i for i, c in enumerate("ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()")}
SHIFTED.update({"_": 0x2d, "+": 0x2e, "{": 0x2f, "}": 0x30, "|": 0x31, ":": 0x33, '"': 0x34, "~": 0x35,
                "<": 0x36, ">": 0x37, "?": 0x38})
KEYS = {"enter": 0x28, "esc": 0x29, "backspace": 0x2a, "tab": 0x2b, "delete": 0x4c, "home": 0x4a, "end": 0x4d,
        "pgup": 0x4b, "pgdn": 0x4e, "right": 0x4f, "left": 0x50, "down": 0x51, "up": 0x52, "f3": 0x3c, "f4": 0x3d,
        "f5": 0x3e, "f10": 0x43, "f11": 0x44, "insert": 0x49}
MODS = {"ctrl": 0xe0, "shift": 0xe1, "alt": 0xe2, "altgr": 0xe6}


def combo(name):
    """'ctrl+shift+s' -> ([modifier usages], usage)"""
    *mods, key = name.split("+") if name != "+" else ["+"]
    return [MODS[m] for m in mods], KEYS.get(key) or PLAIN[key]


class Failure(Exception):
    pass


class Item:
    """A line of the dump: kind "text" x y w h flags"""
    pattern = re.compile(r'^(\s*)(\w+)(?: "(.*)")? (-?\d+) (-?\d+) (\d+) (\d+)((?: \w+)*)$')

    def __init__(self, m, window):
        self.kind, self.text = m.group(2), m.group(3)
        self.x, self.y, self.w, self.h = (int(m.group(i)) for i in range(4, 8))
        self.flags = m.group(8).split()
        self.window = window
        if window and window is not self:
            self.x += window.x
            self.y += window.y

    def centre(self):
        return self.x + self.w // 2, self.y + self.h // 2


class Dump:
    def __init__(self, text):
        self.text, self.items, window = text, [], None
        m = re.search(r"pointer (\d+) (\d+)", text)
        self.pointer = (int(m.group(1)), int(m.group(2))) if m else None
        for line in text.splitlines():
            m = Item.pattern.match(line)
            if not m:
                continue
            item = Item(m, window if m.group(1) else None)
            if item.kind == "window":
                item.window = window = item
            self.items.append(item)

    def all(self, kind, text=None):
        """text: exact, or a compiled pattern"""
        return [i for i in self.items if i.kind == kind and
                (text is None or i.text == text or (hasattr(text, "search") and text.search(i.text or "")))]

    def find(self, kind, text=None):
        found = self.all(kind, text)
        if not found:
            raise Failure(f"no {kind} {text!r} in:\n{self.text}")
        return found[0]


class Input:
    """Keys and mouse, as raw event words for events(), which the drivers have"""
    x = y = None

    def key(self, name):
        mods, usage = combo(name)
        self.events(*[1 << 24 | m for m in mods], 1 << 24 | usage, 2 << 24 | usage, *[2 << 24 | m for m in reversed(mods)])

    def type(self, text):
        for c in text:
            if c in PLAIN:
                self.events(1 << 24 | PLAIN[c], 2 << 24 | PLAIN[c])
            else:
                self.events(1 << 24 | 0xe1, 1 << 24 | SHIFTED[c], 2 << 24 | SHIFTED[c], 2 << 24 | 0xe1)

    def move(self, x, y):
        while (self.x, self.y) != (x, y):
            dx, dy = (max(-2000, min(2000, d)) for d in (x - self.x, y - self.y))
            self.events(3 << 24 | (dx & 0xfff) << 12 | (dy & 0xfff))
            self.x += dx
            self.y += dy

    def button(self, down, n=0):
        self.events(4 << 24 | (0x100 if down else 0) | n)

    def click(self, x, y=None, n=0):
        """At a place, or on an item of a dump"""
        if y is None:
            x, y = x.centre()
        self.move(x, y)
        self.button(1, n)
        self.button(0, n)

    def drag(self, x0, y0, x1, y1):
        self.move(x0, y0)
        self.button(1)
        self.move((x0 + x1) // 2, (y0 + y1) // 2)
        self.move(x1, y1)
        self.button(0)

    def wheel(self, steps):
        self.events(5 << 24 | (steps & 0xff))


class Desk(Input):
    def __init__(self, hdir, conf, cwd=None, env=None):
        self.dir = tempfile.mkdtemp(prefix="n2desk-")
        self.bin = os.path.join(hdir, "bin")
        self.home = cwd or os.path.join(self.dir, "home")
        os.makedirs(self.home, exist_ok=True)
        os.makedirs(self.dir + "/wm.fds")
        os.mkfifo(self.dir + "/input")
        with open(self.dir + "/conf", "w") as f:
            f.write(conf)
        self.env = dict(os.environ, N2D_DISPLAY=self.dir + "/wm", N2D_FB=self.dir + "/fb", N2D_INPUT=self.dir + "/input",
                        N2D_FONTS=os.path.join(hdir, "fonts"), N2D_BIN=self.bin, PATH=self.bin + ":" + os.environ["PATH"],
                        HOME=self.home, ASAN_OPTIONS="detect_leaks=0")
        self.env.update(env or {})
        self.log = open(self.dir + "/log", "w+")
        self.server = subprocess.Popen([self.bin + "/desktop", self.dir + "/conf"], cwd=self.home, env=self.env,
                                       stdout=self.log, stderr=self.log, start_new_session=True)
        self.input = os.open(self.dir + "/input", os.O_RDWR)
        self.wait(lambda: os.path.exists(self.dir + "/wm"), "the server")
        self.dump()

    def ctl(self, *args, check=True):
        r = subprocess.run([self.bin + "/wmctl", *args], env=self.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           timeout=20)
        if check and r.returncode:
            raise Failure(f"wmctl {args}: {r.stdout.decode()}\n{self.output()}")
        return r.stdout.decode()

    def output(self):
        with open(self.dir + "/log") as f:
            return f.read()

    def dump(self):
        d = Dump(self.ctl("dump"))
        self.x, self.y = d.pointer
        return d

    def wait(self, condition, what, seconds=10):
        """Until condition() is true; returns what it returned."""
        end = time.monotonic() + seconds
        while True:
            try:
                r = condition()
            except Failure:
                r = None
            if r:
                return r
            if self.server.poll() is not None:
                raise Failure(f"the server ended ({self.server.returncode}):\n{self.output()}")
            if time.monotonic() > end:
                text = self.ctl("dump", check=False)
                raise Failure(f"waited in vain for {what}\n{text}\n{self.output()}")
            time.sleep(0.03)

    def see(self, kind, text=None, seconds=10):
        return self.wait(lambda: self.dump().find(kind, text), f"{kind} {text!r}", seconds)

    def gone(self, kind, text=None):
        self.wait(lambda: not self.dump().all(kind, text), f"{kind} {text!r} to go")

    # ---- input ----
    def events(self, *words):
        os.write(self.input, struct.pack(f"<{len(words)}I", *words))

    def menu(self, title, item):
        self.click(self.see("menu", title))
        self.click(self.see("item", item))

    # ---- output ----
    def screen(self):
        """(w, h, rgb bytes)"""
        self.dump()
        time.sleep(0.05)            # the last repaint waits for its frame
        self.ctl("shot", self.dir + "/shot.ppm")
        return img.read_ppm(self.dir + "/shot.ppm")

    def shot(self, file):
        img.write_png(file, *self.screen())

    def close(self):
        """Returns what the programs have printed."""
        try:
            self.ctl("quit", check=False)
            self.server.wait(10)
        except subprocess.TimeoutExpired:
            os.killpg(self.server.pid, signal.SIGKILL)      # our own session: only what we started
            self.server.wait()
        os.close(self.input)
        text = self.output()
        self.log.close()
        shutil.rmtree(self.dir, ignore_errors=True)
        return text
