#!/usr/bin/env python3
"""Tests of the desktop on the build machine: host.py HDIR [name...]

HDIR is build/host/desktop (make -C desktop host): the same sources, with address and
undefined-behaviour sanitizers, on a simulated screen (desk.py). UPDATE=1 rewrites the expected
files in pages/ and golden/; look at the difference before committing it. SHOTS=dir keeps pictures."""
import contextlib
import functools
import http.server
import os
import random
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import img  # noqa: E402
from desk import Desk, Failure  # noqa: E402

HDIR = os.path.abspath(sys.argv[1])
UNIT = HDIR + "/bin/unit"
UPDATE = os.environ.get("UPDATE")
os.environ["N2D_FONTS"] = HDIR + "/fonts"
os.environ.setdefault("ASAN_OPTIONS", "hard_rss_limit_mb=1000:quarantine_size_mb=16:max_malloc_fill_size=1048576")      # an endless loop must not eat the machine
CONF = ("size 1024 768\nlayout us\nmenu Terminal = terminal\nmenu Text editor = editor\nmenu Files = files\n"
        "menu Not installed = no-such-program\nmenu About this computer = about\n")
TESTS = []


def test(f):
    TESTS.append(f)
    return f


def unit(*args, status=0, timeout=100, env=None):
    try:
        r = subprocess.run([UNIT, *map(str, args)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout, env=env)
    except subprocess.TimeoutExpired:
        raise Failure(f"unit {args}: not done after {timeout} s") from None
    if r.returncode != status:
        raise Failure(f"unit {args}: status {r.returncode}\n{r.stdout.decode(errors='replace')[-3000:]}")
    return r.stdout.decode()


def equal(got, want, what):
    if got != want:
        raise Failure(f"{what}: got {got!r:.300}, wanted {want!r:.300}")


def expected(name, text):
    path = f"{HERE}/pages/{name}"
    if UPDATE:
        open(path, "w").write(text)
        return
    want = open(path).read()
    if text != want:
        pairs = [(a, b) for a, b in zip(text.splitlines() + [""], want.splitlines() + [""]) if a != b]
        raise Failure(f"{name} differs, first at\n  got  {pairs[0][0]}\n  want {pairs[0][1]}")


def picture(name, w, h, rgb):
    """Equal to golden/NAME.png, pixel by pixel"""
    path = f"{HERE}/golden/{name}.png"
    if UPDATE:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        img.write_png(path, w, h, rgb)
        return
    gw, gh, want = img.read_png(path)
    if (w, h) != (gw, gh) or rgb != want:
        bad = sum(rgb[i:i + 3] != want[i:i + 3] for i in range(0, min(len(rgb), len(want)), 3))
        out = f"{HDIR}/bad-{name}.png"
        img.write_png(out, w, h, rgb)
        raise Failure(f"{name}: {bad} pixels differ from golden/{name}.png (got {out})")


# ---- pure code ----
for part in "buf", "doc", "save", "vt", "keymap":
    def run_part(tmp, part=part):
        unit(part)
    run_part.__name__ = f"unit_{part}"
    TESTS.append(run_part)


@test
def inflate(tmp):
    rng = random.Random(1)
    texts = [b"", b"a", b"abc" * 5000, bytes(rng.randrange(256) for _ in range(70000)), open(__file__, "rb").read() * 3,
             bytes(rng.choice(b"aab") for _ in range(100000)), bytes(300000)]
    for i, text in enumerate(texts):
        for level, strategy in (0, 0), (1, 0), (6, 0), (9, 0), (9, 2), (6, 3), (6, 4):
            c = zlib.compressobj(level, zlib.DEFLATED, 15, 8, strategy)
            data = c.compress(text) + c.flush()
            open(tmp + "/in", "wb").write(data)
            unit("inflate", tmp + "/in", len(text), tmp + "/out")
            equal(open(tmp + "/out", "rb").read(), text, f"text {i} level {level} strategy {strategy}")
    data = bytearray(zlib.compress(texts[4]))
    for k in range(60):             # damage is noticed, by the checksum at the latest
        bad = bytearray(data)
        bad[rng.randrange(2, len(bad))] ^= 1 << rng.randrange(8)
        open(tmp + "/in", "wb").write(bad if k % 2 else data[:rng.randrange(len(data))])
        unit("inflate", tmp + "/in", len(texts[4]), tmp + "/out", status=3)


def png(w, h, depth, kind, rows, extra=b"", interlace=0):
    def chunk(k, b):
        return struct.pack(">I", len(b)) + k + b + struct.pack(">I", zlib.crc32(k + b))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, depth, kind, 0, 0, interlace)) + extra +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def filtered(rows, bpp, rng):
    """Each row with a filter chosen at random"""
    out, prev = b"", bytes(len(rows[0]))
    for row in rows:
        f = rng.randrange(5)
        line = bytearray()
        for i, v in enumerate(row):
            a = row[i - bpp] if i >= bpp else 0
            b, c = prev[i], prev[i - bpp] if i >= bpp else 0
            p = a + b - c
            paeth = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            line.append((v - (0, a, b, (a + b) // 2, paeth)[f]) & 255)
        out += bytes([f]) + line
        prev = row
    return out


@test
def images(tmp):
    rng = random.Random(2)

    def check(data, want, what):
        open(tmp + "/in", "wb").write(data)
        unit("image", tmp + "/in", tmp + "/out")
        equal(img.read_ppm(tmp + "/out"), want, what)

    w, h = 13, 9
    rgb = [[tuple(rng.randrange(256) for _ in range(3)) for _ in range(w)] for _ in range(h)]
    flat = b"".join(bytes(p) for row in rgb for p in row)
    check(png(w, h, 8, 2, filtered([b"".join(map(bytes, r)) for r in rgb], 3, rng)), (w, h, flat), "rgb")
    check(png(w, h, 8, 6, filtered([b"".join(bytes(p) + b"\xff" for p in r) for r in rgb], 4, rng)), (w, h, flat), "rgba")
    check(png(w, h, 16, 2, filtered([b"".join(bytes(v for c in p for v in (c, 7)) for p in r) for r in rgb], 6, rng)), (w, h, flat), "rgb16")
    adam = [(0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4), (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)]
    rows = b""
    for x0, y0, dx, dy in adam:
        part = [b"".join(bytes(rgb[y][x]) for x in range(x0, w, dx)) for y in range(y0, h, dy)]
        if part and part[0]:
            rows += filtered(part, 3, rng)
    check(png(w, h, 8, 2, rows, interlace=1), (w, h, flat), "interlaced")
    for depth in 1, 2, 4, 8:
        index = [[rng.randrange(1 << depth) for _ in range(w)] for _ in range(h)]
        palette = [tuple(rng.randrange(256) for _ in range(3)) for _ in range(1 << depth)]

        def pack(row):
            bits = "".join(f"{v:0{depth}b}" for v in row)
            bits += "0" * (-len(bits) % 8)
            return bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8))
        plte = b"".join(map(bytes, palette))
        extra = struct.pack(">I", len(plte)) + b"PLTE" + plte + struct.pack(">I", zlib.crc32(b"PLTE" + plte))
        body = filtered([pack(r) for r in index], 1, rng)
        check(png(w, h, depth, 3, body, extra), (w, h, b"".join(bytes(palette[v]) for r in index for v in r)), f"palette {depth}")
        grey = b"".join(bytes([v * 255 // ((1 << depth) - 1)] * 3) for r in index for v in r)
        check(png(w, h, depth, 0, body), (w, h, grey), f"grey {depth}")
    check(png(2, 1, 8, 6, b"\0\0\0\0\0\x0a\x14\x1e\xff"), (2, 1, b"\xff\xff\xff\x0a\x14\x1e"), "transparent")
    stride = (w * 3 + 3) // 4 * 4
    body = b"".join(b"".join(bytes(p[::-1]) for p in r).ljust(stride, b"\0") for r in reversed(rgb))
    check(b"BM" + struct.pack("<IHHI", 54 + len(body), 0, 0, 54) + struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(body), 0, 0, 0, 0) + body,
          (w, h, flat), "bmp")
    # a palette said to lie before the file (this wrapped round only where addresses have 32 bits)
    bad = b"BM" + struct.pack("<IHHI", 66, 0, 0, 62) + struct.pack("<IiiHHIIiiII", 2 ** 32 - 78, 1, 1, 1, 1, 0, 4, 0, 0, 0, 0) + bytes(12)
    open(tmp + "/in", "wb").write(bad)
    unit("image", tmp + "/in", tmp + "/out", status=3)
    # GIF: codes of 3 bits with a clear before they would grow
    codes = []
    for y in range(4):
        codes += [4, y % 4, (y + 1) % 4]
    codes.append(5)
    bits = "".join(f"{c:03b}"[::-1] for c in codes)
    bits += "0" * (-len(bits) % 8)
    data = bytes(int(bits[i:i + 8][::-1], 2) for i in range(0, len(bits), 8))
    pal = [(0, 0, 0), (255, 0, 0), (0, 255, 0), (0, 0, 255)]
    gif = (b"GIF89a" + struct.pack("<HHBBB", 2, 4, 0x81, 0, 0) + b"".join(map(bytes, pal)) + b"," + struct.pack("<HHHHB", 0, 0, 2, 4, 0) + b"\2" +
           bytes([len(data)]) + data + b"\0;")
    check(gif, (2, 4, b"".join(bytes(pal[y % 4]) + bytes(pal[(y + 1) % 4]) for y in range(4))), "gif")
    # a picture of no width at the right edge: its pixels would lie outside
    open(tmp + "/in", "wb").write(gif.replace(struct.pack("<HHHH", 0, 0, 2, 4), struct.pack("<HHHH", 2, 0, 0, 4)))
    unit("image", tmp + "/in", tmp + "/out", status=3)
    open(tmp + "/in", "wb").write(png(w, h, 8, 2, filtered([b"".join(map(bytes, r)) for r in rgb], 3, rng)))
    unit("damage", tmp + "/in", 3000)
    open(tmp + "/in", "wb").write(gif)
    unit("damage", tmp + "/in", 3000)


@test
def urls(tmp):
    base = "http://a/b/c/d?q"           # the examples of RFC 3986, section 5.4
    for link, want in {"g": "/b/c/g", "./g": "/b/c/g", "g/": "/b/c/g/", "/g": "/g", "?y": "/b/c/d?y", "g?y": "/b/c/g?y", "#s": "/b/c/d?q#s",
                       "g#s": "/b/c/g#s", "g?y#s": "/b/c/g?y#s", "": "/b/c/d?q", ".": "/b/c/", "./": "/b/c/", "..": "/b/", "../": "/b/",
                       "../g": "/b/g", "../..": "/", "../../": "/", "../../g": "/g", "../../../g": "/g", "/./g": "/g", "/../g": "/g", "g.": "/b/c/g.",
                       "..g": "/b/c/..g", "./../g": "/b/g", "./g/.": "/b/c/g/", "g/./h": "/b/c/g/h", "g/../h": "/b/c/h"}.items():
        equal(unit("url", base, link).strip(), "http://a" + want, link)
    equal(unit("url", base, "//g").strip(), "http://g/", "//g")
    equal(unit("url", base, "HTTP://Host:81/x y").strip(), "http://host:81/x%20y", "absolute")
    equal(unit("url", "file:///home/a.html", "b.png").strip(), "file:///home/b.png", "file")
    for link in "http://a\r\nX-Header: b/", "http://a b/", "http://a\tb/", "//a\x7f/", "http://" + "a" * 128 + "/", "http://a:99999/":
        equal(unit("url", base, link).strip(), "bad", link)     # no computer has such a name


@test
def pages(tmp):
    for file in sorted(os.listdir(HERE + "/pages")):
        if file.endswith(".html"):
            path = f"{HERE}/pages/{file}"
            expected(file[:-5] + ".tree", unit("tree", path, 600))
            expected(file[:-5] + ".layout", unit("layout", path, 600))
            unit("damage", path, 700)


def layout(tmp, html, width=600, timeout=100):
    open(tmp + "/page.html", "wb").write(html if isinstance(html, bytes) else html.encode())
    return unit("layout", tmp + "/page.html", width, timeout=timeout)


@test
def nested_selectors(tmp):
    """The parts of a selector are not tried against the ancestors in every combination."""
    style = "<style>.q div div div div div { color: red } .r > div div > b div i { color: #00ff00 }</style>"
    layout(tmp, style + "<div>" * 190 + "a", timeout=10)
    text = layout(tmp, style + "<div class=r><div><p><div><b><b><div><i>in</i></div></b></b></div><i>out</i>", timeout=10)
    assert re.search('#00ff00 .*"in"', text) and re.search('#1c1f22 .*"out"', text), text


@test
def colour_with_nul(tmp):
    layout(tmp, b"<style>p { color: red\0" + b"x" * 300 + b"}</style><p>a")


@test
def big_numbers(tmp):
    """Sizes that do not fit an int, alone or added up; the sanitizer looks for them."""
    big = "999999999"
    for name in "width", "height", "margin", "padding", "font-size", "line-height", "border-width", "max-width":
        layout(tmp, "".join("".join(f"<div style='{name}:{sign}{big}{unit}'>" for sign in ("", "-") * 5) + "a<span>b</span>" + "</div>" * 10
                            for unit in ("in", "cm", "mm", "em", "rem", "%", "px", "pt")))
    layout(tmp, f"<p style='color:rgb({big}%,-{big}%,{big},{big}%)'>a")
    layout(tmp, f"<style>@media (min-width:{big}em) {{ p {{ color: red }} }} table {{ border-spacing: {big}px }}</style><p>a<table><tr><td>b")
    for size in big, big * 9, "2147483647", "-2147483648":
        layout(tmp, f"<font size='+{size}'>a<font size='{size}'>b")
        layout(tmp, f"<table width='{size}%' cellpadding={size} cellspacing={size} border={size}><tr><td width={size} height={size}>a<td>b")
        layout(tmp, f"<ol start={size}><li>a<li>b<li value={size}>c<li>d")
        layout(tmp, f"<img width={size} height={size} alt=a><hr width={size}><input size={size}><textarea rows={size} cols={size}></textarea>")
    tags = "p", "span", "b style='display:inline-block'", "table", "td", "li", "img"
    for style in "height:99999px;width:99999px", "padding:99999px", "margin:99999px", "margin:-99999px", "white-space:nowrap;padding:99999px":
        style = f"<style>p, span, b, table, td, li, img {{ {style} }}</style>"
        layout(tmp, style + "".join(f"<{tag}>a" * 25000 for tag in ("p", "span")))
        layout(tmp, style + "".join((f"<{tag}>a" * 3 + "<div>") * 25 for tag in tags))


@test
def big_pages(tmp):
    """Little text that wants much memory: the browser keeps to a part of what a small machine has."""
    note = "The page is too big"
    few = dict(os.environ, ASAN_OPTIONS="hard_rss_limit_mb=350:quarantine_size_mb=1:max_malloc_fill_size=1:malloc_context_size=0")
    for html, cut in (("<b>" * 2500000, True), ("<p " + "a " * 3500000 + ">x", True), ("<p a>" * 1500000, True), ("a<br>" * 1500000, True),
                      ("<style>" + ("a," * 99 + "b{top:0;margin:0}") * 34000 + "</style><p>x", False),
                      ("<style>" + "b{" + "margin:0;" * 800000 + "}</style><p>x", False),
                      ("<p style='" + "margin:0;" * 800000 + "'>x", False),
                      ("<pre>" + "x" * 7000000, False), ("<pre>" + "a\n" * 3500000, True), ("<p style='width:1px'>" + "a " * 3500000, True)):
        open(tmp + "/page.html", "w").write(html)
        text = unit("layout", tmp + "/page.html", 600, env=few)
        equal(note in text, cut, "the page is cut: " + html[:30])
        assert cut or "x" in text


@test
def long_things(tmp):
    """What is long takes time in proportion; the numbers are such that its square would be minutes."""
    text = layout(tmp, "<p>" + "x" * 1000000, timeout=20)
    equal(sum(len(m) for m in re.findall(r'"(x+)"', text)), 1000000, "letters of a long word")
    text = layout(tmp, "<ol start=5><li>x<li value=9>x<li>" + "<li>x" * 45000 + "</ol>", timeout=20)
    equal(re.findall(r'"(\d+)\."', text), [str(n) for n in [5, *range(9, 45011)]], "numbers of a long list")
    layout(tmp, "<table>" + "<caption>x" * 20000 + "<tr><td>y</table>", timeout=20)


class Handler(http.server.SimpleHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def do_GET(self):
        answers = {
            "/chunked": b"Content-Type: text/plain; charset=UTF-8\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nWiki\r\n6;x=y\r\npedia \r\n0\r\n\r\n",
            "/close": b"Content-Type: text/html\r\n\r\n<p>until the end",
            "/moved": b"Location: chunked\r\nContent-Length: 0\r\n\r\n",
            "/loop": b"Location: /loop\r\nContent-Length: 0\r\n\r\n",
            "/short": b"Content-Length: 5\r\n\r\nhelloEXTRA"}
        path = self.path.split("?")[0]
        if path not in answers:
            super().do_GET()
            return
        code = b"302 Found" if path in ("/moved", "/loop") else b"200 OK"
        data = b"HTTP/1.1 " + code + b"\r\n" + answers[path]
        for i in range(0, len(data), 40):       # in pieces
            self.wfile.write(data[i:i + 40])
            self.wfile.flush()
            time.sleep(0.002)
        self.close_connection = True


def wait_for(condition, what, seconds=10):
    end = time.monotonic() + seconds
    while not condition():
        if time.monotonic() > end:
            raise Failure("waited in vain for " + what)
        time.sleep(0.03)


class Site:
    def __init__(self, directory):
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(Handler, directory=directory))
        self.url = f"http://127.0.0.1:{self.server.server_port}/"
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def close(self):
        self.server.shutdown()
        self.server.server_close()


@test
def fetching(tmp):
    os.mkdir(tmp + "/www")
    big = os.urandom(300000)
    open(tmp + "/www/big.bin", "wb").write(big)
    site = Site(tmp + "/www")
    try:
        for path, line, body in (("chunked", "200 text/plain utf-8||chunked", b"Wikipedia "), ("moved", "200 text/plain utf-8||chunked", b"Wikipedia "),
                                 ("close", "200 text/html ||close", b"<p>until the end"), ("short", "200 text/html ||short", b"hello"),
                                 ("big.bin", "200 application/octet-stream ||big.bin", big)):
            got = unit("fetch", site.url + path, tmp + "/out").strip().replace("|" + site.url, "|")
            equal(got, line, path)
            equal(open(tmp + "/out", "rb").read(), body, path)
        assert "round in circles" in unit("fetch", site.url + "loop", tmp + "/out")
        assert unit("fetch", site.url + "none", tmp + "/out").startswith("404 text/html")
        assert "|" in unit("fetch", "http://127.0.0.1:1/", tmp + "/out")
        assert "does not know" in unit("fetch", "https://example.org/", tmp + "/out")
        unit("fetch", f"file://{tmp}/www/", tmp + "/out")
        assert b'href="./big.bin"' in open(tmp + "/out", "rb").read()
    finally:
        site.close()


class Raw:
    """A server that says exactly what it is told, whatever it is asked"""
    def __init__(self):
        self.socket, self.answer = socket.create_server(("127.0.0.1", 0)), b""
        self.url = f"http://127.0.0.1:{self.socket.getsockname()[1]}/"
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        while True:
            try:
                c, _ = self.socket.accept()
            except OSError:
                return
            c.recv(10000)
            c.sendall(self.answer)
            c.close()

    def close(self):
        self.socket.close()


@test
def odd_answers(tmp):
    """Servers that lie or make no sense"""
    raw = Raw()
    for answer, line, body in (
            (b"HTTP/1.1\r\n\r\n" + b"x" * 8176, "0 text/html ||", b"x" * 8176),            # no status, and no blank anywhere
            (b"HTTP/1.1\n\nx 200", "0 text/html ||", b"x 200"),
            (b"HTTP/1.1 200\nContent-Length: 99999999999\n\nabc", "200 text/html ||", b"abc"),
            (b"HTTP/1.1 200\nTransfer-Encoding: chunked\n\n2\nab\nffffffffffffffff\nc", "200 text/html ||", b"2\nab\nffffffffffffffff\nc")):
        raw.answer = answer
        equal(unit("fetch", raw.url, tmp + "/out").strip(), line + raw.url, answer[:60])
        equal(open(tmp + "/out", "rb").read(), body, answer[:60])
    # the web has no business with our files
    open(tmp + "/secret", "w").write("secret")
    raw.answer = f"HTTP/1.1 302 Found\r\nLocation: file://{tmp}/secret\r\n\r\n".encode()
    assert "|The server sends us to" in unit("fetch", raw.url, tmp + "/out")
    equal(open(tmp + "/out", "rb").read(), b"", "a file by way of the web")
    os.mkfifo(tmp + "/pipe")                                # devices and pipes might never end
    for name in "pipe", "socket":
        if name == "socket":
            socket.socket(socket.AF_UNIX).bind(tmp + "/socket")
        assert "This is not a file" in unit("fetch", f"file://{tmp}/{name}", tmp + "/out", timeout=10)
    assert "This is not a file" in unit("fetch", "file:///dev/zero", tmp + "/out")
    raw.close()


def fuzz(tmp, times, *picture):
    """FUZZ_SEED and FUZZ_TIMES (a factor) for other and longer runs; the input that did harm is kept."""
    seed, times = int(os.environ.get("FUZZ_SEED", 1)), times * int(os.environ.get("FUZZ_TIMES", 1))
    try:
        unit("fuzz", seed, times, tmp + "/fuzz", *picture, timeout=100 + times / 20)
    except Failure as e:
        shutil.copy(tmp + "/fuzz", HDIR + "/fuzz-input")
        raise Failure(f"seed {seed}, input in {HDIR}/fuzz-input: {e}") from None


@test
def fuzz_pages(tmp):
    fuzz(tmp, 2000)


@test
def fuzz_pictures(tmp):
    rng = random.Random(4)
    raw = rng.randbytes
    chunk = struct.pack(">I", 48) + b"PLTE" + raw(48) + bytes(4) + struct.pack(">I", 4) + b"tRNS" + raw(4) + bytes(4)
    seeds = [png(9, 7, 8, 6, b"".join(bytes([y % 5]) + raw(36) for y in range(7))),
             png(17, 5, 4, 3, b"".join(bytes([y % 5]) + raw(9) for y in range(5)), chunk),
             png(3, 3, 16, 2, b"".join(bytes([1]) + raw(n) for n in (6, 12, 6, 6, 18)), interlace=1)]
    for bits in 1, 4, 8, 24, 32:
        palette = raw(4 << bits) if bits <= 8 else b""
        seeds.append(b"BM" + struct.pack("<IHHI", 0, 0, 0, 54 + len(palette)) + struct.pack("<IiiHHIIiiII", 40, 13, 6, 1, bits, 0, 0, 0, 0, 0, 0) +
                     palette + raw((13 * bits + 31) // 32 * 4 * 6))
    seeds.append(b"GIF89a" + struct.pack("<HHBBB", 2, 4, 0x81, 0, 0) + raw(12) + b"!\xf9\4\1\0\0\2\0," + struct.pack("<HHHHB", 0, 0, 2, 4, 64) + b"\2\5" +
                 bytes([0x44, 0x24, 0x89, 0x23, 0x05]) + b"\0;")
    for data in seeds:
        open(tmp + "/seed", "wb").write(data)
        fuzz(tmp, 3000, tmp + "/seed")


@test
def fuzz_answers(tmp):
    """HTTP: whatever comes, the fetching ends, and with something that makes sense"""
    rng = random.Random(int(os.environ.get("FUZZ_SEED", 1)))
    raw = Raw()
    parts = [b"HTTP/1.1 ", b"200", b" OK", b"302", b"100 Continue", b"\r\n", b"\n", b"\n\n", b"\r\n\r\n", b"Content-Length: ", b"Transfer-Encoding: chunked", b"5",
             b"-1", b"4294967296", b"ffffffff", b"0", b"\0", b"Content-Type: text/html; charset=", b"\"", b"Location: ", b"//", b"http://", b"x" * 5000, b":", b"\t"]
    order = [0, 1, 2, 5, 9, 11, 5, 17, 18, 5, 10, 5, 5, 11, 5, 22, 5, 15, 5, 5]
    for i in range(120 * int(os.environ.get("FUZZ_TIMES", 1))):
        chosen = [parts[k] for k in order]
        for _ in range(rng.randrange(1, 6)):
            k = rng.randrange(len(chosen))
            chosen[k:k + rng.randrange(3)] = [rng.choice(parts) for _ in range(rng.randrange(3))]
        raw.answer = b"".join(chosen)
        try:
            unit("fetch", raw.url, tmp + "/out", timeout=20)
        except Failure as e:
            raise Failure(f"{raw.answer!r:.500}: {e}") from None
    raw.close()


# ---- the whole desktop ----
def desktop(**kw):
    """Decorator: the test gets a running desktop, which must end without complaints."""
    def wrap(f):
        def run(tmp):
            path = f"{tmp}/bin:{HDIR}/bin:{os.environ['PATH']}"     # in tmp/bin, programs of the test's own
            d = Desk(HDIR, CONF + kw.get("conf", ""), env={"PS1": "$ ", "ENV": "", "LC_ALL": "C.UTF-8", "PATH": path})
            try:
                f(d, tmp)
                if os.environ.get("SHOTS"):
                    d.shot(f"{os.environ['SHOTS']}/{f.__name__}.png")
            finally:
                text = d.close()
            if "ERROR" in text or "runtime error" in text:
                raise Failure(text[-3000:])
        run.__name__ = f.__name__
        TESTS.append(run)
        return run
    return wrap


def window_picture(d, name, title):
    """The window at the top, away from the pointer"""
    d.move(1020, 5)
    w = d.see("window", title)
    sw, _, rgb = d.screen()
    x, y, cw, ch = w.x - 1, w.y - 24, w.w + 2, w.h + 25
    picture(name, cw, ch, img.crop(sw, rgb, x, y, cw, ch))


@desktop()
def windows(d, tmp):
    equal([i.text for i in d.dump().all("window")], [], "windows at the start")
    d.move(1020, 5)
    w, _, rgb = d.screen()
    picture("wallpaper", 400, 120, img.crop(w, rgb, 0, 648, 400, 120))
    d.click(d.see("button", "N2D"))
    items = [i.text for i in d.dump().all("menu")]
    equal(items, ["Terminal", "Text editor", "Files", "About this computer", "Close the desktop"], "menu")
    d.click(d.see("menu", "About this computer"))
    a = d.see("window", "About this computer")
    d.drag(a.x + 50, a.y - 10, a.x + 350, a.y + 90)         # move
    b = d.see("window")
    equal((b.x, b.y, b.w), (a.x + 300, a.y + 100, a.w), "moved")
    d.ctl("run", "editor")
    e = d.see("window", re.compile("Editor"))
    assert "focused" in e.flags
    d.drag(e.x + 200, e.y - 10, e.x + 200, e.y + 300)       # uncovers the other
    d.click(b.x + 200, b.y - 10)
    d.wait(lambda: d.dump().all("window")[0].text == "About this computer", "raised")
    d.key("alt+tab")
    d.wait(lambda: d.dump().all("window")[0].text != "About this computer", "next window")
    d.drag(e.x + 100, e.y + 290, e.x + 100, e.y - 10)
    e = d.see("window", re.compile("Editor"))
    d.drag(e.x + e.w, e.y + e.h, e.x + e.w - 100, e.y + e.h - 50)   # resize by the corner
    d.wait(lambda: d.dump().find("window").w == e.w - 100, "resized")
    equal(d.dump().find("window").h, e.h - 50, "height")
    d.click(e.x + e.w - 100 - 36, e.y - 12)                 # maximize, and back
    d.wait(lambda: d.dump().find("window").w == 1022, "maximized")
    d.click(1022 - 36, 12)
    d.wait(lambda: d.dump().find("window").w == e.w - 100, "restored")
    e = d.dump().find("window")
    d.click(e.x + e.w - 60, e.y - 12)                       # minimize; its task brings it back
    d.wait(lambda: "hidden" in d.dump().find("window", re.compile("Editor")).flags, "hidden")
    d.click(d.see("task", re.compile("Editor")))
    d.wait(lambda: "focused" in d.dump().find("window", re.compile("Editor")).flags, "back")
    d.key("alt+f4")
    d.gone("window", re.compile("Editor"))
    d.click(d.see("button", "Close"))
    d.gone("window")


WRITER = """#!/usr/bin/env python3
import os, sys, time
if not os.path.exists(os.path.dirname(__file__) + "/model"):
    sys.exit("llm: cannot read the model")
with open(os.path.dirname(__file__) + "/started", "a") as f:
    f.write(f"{os.getpid()} {sys.argv[1:]}\\n")
seed, prompt = int(sys.argv[2]), sys.argv[3]
words = f"{prompt}, there was a story number {seed}.\\n" + "It went on and on. " * 60 + "\\nThe last line."
for i, w in enumerate(words.split(" ")):
    print(w if i == 0 else " " + w, end="", flush=True)
    time.sleep(0.005 if seed < 50 else 0.1)
print()
"""


@desktop()
def stories(d, tmp):
    """The window for llm, with another program in its place: the real one does not run here"""
    def started():
        with contextlib.suppress(FileNotFoundError):
            return [line.split(" ", 1) for line in open(tmp + "/bin/started").read().splitlines()]
        return []

    def runs(pid):
        return os.path.exists(f"/proc/{pid}")

    def ended(n):
        """Of the n writers that there have been, none is left: not even as a zombie."""
        equal(len(started()), n, "writers")
        d.wait(lambda: not any(runs(pid) for pid, _ in started()), "the end of the writers")

    os.mkdir(tmp + "/bin")
    begin = "Once upon a time"
    # without the program, and then without its model: a sentence says so
    if shutil.which("llm", path=d.env["PATH"]):
        raise Failure("there is an llm in PATH; this test needs its own")
    d.ctl("run", "stories", "-seed", "7")
    equal(d.see("field").text, begin, "the beginning that it proposes")
    d.click(d.see("button", "Write"))
    d.see("line", re.compile("llm, is not installed here"))
    d.see("label", re.compile("^There is no story"))
    d.key("alt+f4")
    d.gone("window")

    with open(tmp + "/bin/llm", "w") as f:
        f.write(WRITER)
    os.chmod(tmp + "/bin/llm", 0o755)
    d.ctl("run", "stories", "-seed", "7")
    d.click(d.see("button", "Write"))
    d.see("line", "llm: cannot read the model")
    d.see("label", re.compile("^There is no story"))
    equal(started(), [], "writers without a model")

    # a story to its end, wrapped, with its end in sight; the same seed, then the next
    open(tmp + "/bin/model", "w").close()
    d.click(d.see("button", "Write"))
    d.see("label", "Written (seed 7)", 20)
    ended(1)
    equal(started()[0][1], f"['-seed', '7', '{begin}']", "arguments")
    d.see("line", "The last line.")
    d.key("pgup")
    d.key("pgup")
    d.see("line", f"{begin}, there was a story number 7.")
    w = d.dump().find("window", "Stories")
    window_picture(d, "stories", "Stories")
    lines = [i for i in d.dump().all("line")]
    equal(len(lines) > 5 and all(i.text == i.text.strip() for i in lines), True, "lines broken between words")
    d.drag(w.x + w.w, w.y + w.h, w.x + w.w - 150, w.y + w.h - 100)      # narrower: other lines, the same words
    d.wait(lambda: d.dump().find("window").w == w.w - 150, "resized")
    d.wait(lambda: d.dump().all("line") and max(len(i.text) for i in d.dump().all("line")) < max(len(i.text) for i in lines), "wrapped again")
    d.click(d.see("button", "Another one"))
    d.see("label", "Written (seed 8)", 20)
    ended(2)
    d.key("alt+f4")
    d.gone("window")

    # slow ones: the text comes as it is written, and every way to leave ends the writer
    d.ctl("run", "stories", "-seed", "60", "The", "cat")
    equal(d.see("field").text, "The cat", "the beginning from the command line")
    d.type("-The dog\n")                                     # in place of what is selected
    d.see("line", re.compile("^ -The dog, there was"))
    d.see("label", "Writing... (seed 60)")
    d.click(d.see("button", "Stop"))
    d.see("label", "Stopped (seed 60)")
    ended(3)
    d.see("line", re.compile("^ -The dog, there was"))      # what there was stays
    d.click(d.see("button", "Write"))
    d.wait(lambda: len(started()) == 4, "the fourth")
    d.click(d.see("button", "Another one"))
    d.wait(lambda: len(started()) == 5, "the fifth")
    d.wait(lambda: not runs(started()[3][0]), "the end of the fourth, for the fifth")
    d.see("label", "Writing... (seed 61)")
    equal(runs(started()[4][0]), True, "the fifth writes")
    d.key("alt+f4")
    d.gone("window")
    ended(5)
    d.ctl("run", "stories", "-seed", "70")
    d.click(d.see("button", "Write"))
    d.wait(lambda: len(started()) == 6, "the sixth")
    d.ctl("quit", check=False)                              # the desktop goes first
    d.server.wait(10)
    end = time.monotonic() + 10
    while runs(started()[5][0]):
        if time.monotonic() > end:
            raise Failure("the writer goes on without the desktop")
        time.sleep(0.03)


@desktop(conf="autostart terminal\n")
def terminal(d, tmp):
    d.see("line", "$")
    d.type("echo Hello, $((6 * 7)); stty size\n")
    d.see("line", "Hello, 42")
    d.see("line", "25 80")
    w = d.see("window", "Terminal")
    window_picture(d, "terminal", "Terminal")
    d.type("cat\n")
    d.type("one\n")
    d.wait(lambda: len(d.dump().all("line", "one")) == 2, "cat's echo")
    d.key("ctrl+c")
    d.wait(lambda: d.dump().text.count('line "$"') == 1, "the prompt after ^C")
    d.drag(w.x + w.w, w.y + w.h, w.x + w.w + 80, w.y + w.h + 32)
    d.wait(lambda: d.dump().find("window").w == w.w + 80, "resized")
    d.type("stty size\n")
    d.see("line", "27 90")
    d.type("seq 1 100\n")
    d.see("line", "100")
    d.key("shift+pgup")
    d.see("line", "60")
    line = d.see("line", "60")
    d.click(line.x + 4, line.y + 8)                         # double click, copy, paste
    d.button(1)
    d.button(0)
    d.key("ctrl+shift+c")
    d.type("echo x")
    d.key("ctrl+shift+v")
    d.type("\n")
    d.see("line", "x60")
    d.type("printf '\\033]0;New title\\007'\n")
    d.see("window", "New title")
    d.type("exit\n")
    d.gone("window")


@desktop()
def editor(d, tmp):
    d.ctl("run", "editor", "notes.c")
    d.see("status", "New file")
    d.type("/* A note */\nint main(void)\n{\nreturn 42;\n}\n")
    d.key("up")
    d.key("up")
    d.type("\t")
    d.see("line", "    return 42;")
    window_picture(d, "editor", re.compile("Editor"))
    d.key("ctrl+s")
    d.see("status", "Saved")
    text = "/* A note */\nint main(void)\n{\n    return 42;\n}\n"
    equal(open(d.home + "/notes.c").read(), text, "the file")
    d.key("ctrl+f")
    d.see("question", "Find:")
    d.type("main\n")
    d.wait(lambda: "selected 4" in d.dump().text, "found")
    d.type("start")
    d.see("line", "int start(void)")
    d.key("ctrl+z")
    d.see("line", "int main(void)")
    d.key("ctrl+y")
    d.see("line", "int start(void)")
    d.key("ctrl+a")
    d.key("ctrl+c")
    d.key("end")
    d.key("ctrl+v")
    d.wait(lambda: len(d.dump().all("line", "int start(void)")) == 2, "pasted")
    d.menu("File", "Quit")
    d.see("question")
    d.key("esc")
    d.gone("question")
    d.menu("File", "Quit")
    d.click(d.see("button", "Save"))
    d.gone("window")
    equal(open(d.home + "/notes.c").read(), text.replace("main", "start") * 2, "the file")
    # a file of several megabytes opens and goes to its end at once
    with open(d.home + "/big.c", "w") as f:
        for i in range(150000):
            f.write(f"int variable_{i} = {i}; /* number {i} */\n")
    d.ctl("run", "editor", "big.c")
    d.see("line", re.compile("variable_0 "))
    begun = time.monotonic()
    d.key("ctrl+g")
    d.see("question")
    d.type("150000\n")
    d.see("line", re.compile("variable_149999 "))
    for i in range(40):
        d.type("x\n")
    d.wait(lambda: "cursor line 150040" in d.dump().text, "typed")
    if time.monotonic() - begun > 15:
        raise Failure("the editor is slow with a big file")


@desktop()
def editor_and_other_programs(d, tmp):
    """What another program has written is not replaced without a question."""
    path = d.home + "/shared.txt"
    open(path, "w").write("one\n")
    d.ctl("run", "editor", "shared.txt")
    d.see("line", "one")
    d.type("my ")
    open(path, "w").write("from another program\n")
    d.key("ctrl+s")
    d.see("question", re.compile("Replace it"))
    d.key("esc")
    d.gone("question")
    equal(open(path).read(), "from another program\n", "the file")
    d.key("ctrl+s")
    d.click(d.see("button", "Replace"))
    d.see("status", "Saved")
    equal(open(path).read(), "my one\n", "the file")
    d.type("x")
    d.key("ctrl+s")                                         # no question about what we wrote ourselves
    d.wait(lambda: open(path).read() == "my xone\n", "the second save")
    open(d.home + "/precious", "w").write("precious\n")
    d.menu("File", "Save as...")
    d.key("ctrl+a")
    d.type("precious\n")
    d.click(d.see("button", "Cancel"))
    equal(open(d.home + "/precious").read(), "precious\n", "the other file")
    # a question about leaving that was given up does not come back with a later "Save as"
    d.menu("File", "New")
    d.type("text")
    d.menu("File", "Quit")
    d.click(d.see("button", "Save"))
    d.see("question", "Save as:")
    d.key("esc")
    d.gone("question")
    d.menu("File", "Save as...")
    d.type("third\n")
    d.see("status", "Saved")
    d.see("line", "text")
    # nor with a later "Save", whichever of the two questions was given up
    d.type("more ")
    open(d.home + "/third", "w").write("from another program\n")
    d.menu("File", "Quit")
    d.click(d.see("button", "Save"))
    d.click(d.see("button", "Cancel"))
    d.gone("question")
    d.key("ctrl+s")
    d.click(d.see("button", "Replace"))
    d.see("status", "Saved")
    d.menu("File", "New")
    d.type("unnamed")
    d.menu("File", "Quit")
    d.click(d.see("button", "Save"))
    d.see("question", "Save as:")
    d.key("esc")
    d.gone("question")
    d.key("ctrl+s")
    d.see("question", "Save as:")
    d.type("fourth\n")
    d.see("status", "Saved")
    d.see("line", "unnamed")


@desktop(conf="autostart terminal\n")
def rescued_texts(d, tmp):
    """The desktop, or the terminal, goes away under an editor with changes: they are not lost."""
    for name in "a", "b", "c":
        open(f"{d.home}/{name}", "w").write("old")
    d.see("line", "$")
    d.type("edit a\n")
    d.see("line", re.compile("1 old"))
    d.type("new ")
    d.see("line", re.compile("new old"))
    d.key("alt+f4")                                         # the terminal's window
    wait_for(lambda: os.path.exists(d.home + "/a.rescue~"), "the text of the editor in the terminal")
    equal(open(d.home + "/a.rescue~").read(), "new old", "the text of the editor in the terminal")
    os.unlink(d.home + "/a.rescue~")
    d.gone("window")
    open(tmp + "/edit.sh", "w").write(f"echo $$ >{tmp}/pid; exec edit a\n")
    d.ctl("run", "terminal", "sh", tmp + "/edit.sh")        # the same while edit asks something
    d.see("line", re.compile("1 old"))
    d.type("newer ")
    d.see("line", re.compile("newer old"))
    open(d.home + "/a", "w").write("old, but another one")
    d.key("ctrl+s")
    d.see("line", re.compile("Replace it"))
    pid = int(open(tmp + "/pid").read())
    d.key("alt+f4")
    wait_for(lambda: os.path.exists(d.home + "/a.rescue~"), "the text of the editor that asks")
    equal(open(d.home + "/a.rescue~").read(), "newer old", "the text of the editor that asks")
    wait_for(lambda: not os.path.exists(f"/proc/{pid}") or " Z " in open(f"/proc/{pid}/stat").read(), "the end of edit")
    open(d.home + "/a", "w").write("old")
    d.ctl("run", "editor", "b")
    d.see("line", "old")
    d.type("thrown away ")
    d.menu("File", "Quit")
    d.click(d.see("button", "Discard"))
    d.gone("window")
    d.ctl("run", "editor", "c")
    d.see("line", "old")
    d.ctl("run", "editor")
    d.wait(lambda: len(d.dump().all("window")) == 2, "two editors")
    d.type("no name")
    d.click(d.see("task", re.compile("^c ")))
    d.type("other ")
    d.see("line", "other old")
    d.ctl("quit")
    d.server.wait(10)
    for name, text in ("c", "other old"), ("unnamed", "no name"):
        wait_for(lambda: os.path.exists(f"{d.home}/{name}.rescue~"), "the text of " + name)
        equal(open(f"{d.home}/{name}.rescue~").read(), text, "the rescued text of " + name)
    equal(sorted(os.listdir(d.home)), ["a", "a.rescue~", "b", "c", "c.rescue~", "unnamed.rescue~"], "files")
    equal([open(f"{d.home}/{name}").read() for name in "abc"], ["old"] * 3, "the files themselves")


@desktop(conf="autostart terminal\n")
def edit_in_terminal(d, tmp):
    d.see("line", "$")
    d.type("edit list.txt\n")
    d.see("line", re.compile("New file"))
    d.type("first\nsecond\nthird")
    d.key("home")
    d.key("shift+up")
    d.key("ctrl+x")
    d.key("end")
    d.type("\n")
    d.key("ctrl+v")
    d.see("line", re.compile("  3 second"))
    d.key("ctrl+s")
    d.see("line", re.compile("Saved"))
    d.key("ctrl+q")
    d.see("line", "$ edit list.txt")
    d.type("cat list.txt\n")
    d.see("line", "second")
    equal(open(d.home + "/list.txt").read(), "first\nthird\nsecond\n", "the file")


@desktop()
def browser(d, tmp):
    os.mkdir(tmp + "/www")
    for f in os.listdir(HERE + "/pages"):
        shutil.copy(f"{HERE}/pages/{f}", tmp + "/www")
    for f in "index.html", "machine.html", "elements.html", "network.html", "hello.txt":
        shutil.copy(f"{HERE}/../../crates/emu/src/net/www/{f}", tmp + "/www")
    img.write_png(tmp + "/www/a.png", 120, 60, bytes(v for y in range(60) for x in range(120) for v in (x * 2, y * 4, 128)))
    site = Site(tmp + "/www")
    try:
        d.ctl("run", "browser", site.url + "mixed.html")
        d.see("window", "Test \u2014 page - Browser")
        d.wait(lambda: "ready" in d.dump().find("image").flags, "the picture")
        p = d.see("page")
        d.move(1020, 5)
        w, _, rgb = d.screen()
        picture("page", p.w, p.h, img.crop(w, rgb, p.x, p.y, p.w, p.h))
        d.click(d.see("link", "End"))                       # within the page
        d.see("words", "The end.")
        d.key("home")
        d.click(d.see("input", "search"))
        d.key("backspace")
        d.type("ch & co")
        d.click(d.see("check"))
        d.click(d.see("submit", "Go"))
        d.see("page", site.url + "elements.html?q=searcch+%26+co")
        d.click(d.see("link", "a relative link"))
        d.see("page", site.url + "machine.html")
        d.key("alt+left")
        d.see("page", site.url + "elements.html?q=searcch+%26+co")
        d.click(d.see("button", "\u2192"))
        d.see("page", site.url + "machine.html")
        d.key("ctrl+l")
        d.type(site.url + "hello.txt\n")
        d.see("page", site.url + "hello.txt")
        d.key("ctrl+l")
        d.type(site.url + "not-there\n")
        d.see("words", re.compile("404"))
        d.key("ctrl+l")
        d.type("https://example.org\n")
        d.see("words", re.compile("does not know"))
        d.key("backspace")
        d.see("words", re.compile("404"))
    finally:
        site.close()


@desktop()
def web_and_files(d, tmp):
    """A page from the web cannot show files of this computer; a page that is a file can."""
    os.mkdir(tmp + "/www")
    img.write_png(tmp + "/www/a.png", 12, 6, bytes(216))
    open(tmp + "/www/hide.css", "w").write("i { display: none }")
    page = f"<link rel=stylesheet href='file://{tmp}/www/hide.css'><p>words <i>hidden</i><p><img width=12 src='file://{tmp}/www/a.png'>"
    open(tmp + "/www/web.html", "w").write(page + "<img width=13 src=a.png>")
    open(tmp + "/www/file.html", "w").write(page)
    site = Site(tmp + "/www")
    try:
        d.ctl("run", "browser", site.url + "web.html")
        d.wait(lambda: any(i.w == 13 and "ready" in i.flags for i in d.dump().all("image")), "the picture from the web")
        equal([i.flags for i in d.dump().all("image") if i.w == 12], [[]], "the picture from the disk")
        d.see("words", "hidden")
        d.key("ctrl+l")
        d.type(tmp + "/www/file.html\n")
        d.wait(lambda: "ready" in d.dump().find("image").flags, "the picture from the disk")
        d.gone("words", "hidden")
    finally:
        site.close()


@desktop()
def greedy_pages(d, tmp):
    """Pages with too many style sheets, pictures and pixels are shown, without all of them."""
    os.mkdir(tmp + "/www")
    codes = "".join(f"{c:03b}"[::-1] for c in (4, 1, 5)).ljust(16, "0")
    big = (b"GIF89a" + struct.pack("<HHBBB", 3000, 2700, 0x81, 0, 0) + bytes(range(12)) + b"," + struct.pack("<HHHHB", 0, 0, 3000, 2700, 0) + b"\2" +
           bytes([2, int(codes[:8][::-1], 2), int(codes[8:][::-1], 2)]) + b"\0;")         # 32 megabytes from 45 bytes
    img.write_png(tmp + "/www/a.png", 12, 6, bytes(216))
    for i in range(6):
        open(f"{tmp}/www/{i}.gif", "wb").write(big)
    open(tmp + "/www/bombs.html", "w").write("".join(f"<img width=20 height=20 src={i}.gif>" for i in range(6)) + "<p>The end")
    open(tmp + "/www/sheets.html", "w").write("<link rel=stylesheet href=x:y>" * 4000 + "<p>All sheets")
    open(tmp + "/www/pictures.html", "w").write("<p>First" + "".join(f"<img src=x:{i}>" for i in range(20000)) + "<p>Last")
    site = Site(tmp + "/www")
    try:
        d.ctl("run", "browser", site.url + "bombs.html")
        d.wait(lambda: any("ready" in i.flags for i in d.dump().all("image")), "a picture")
        time.sleep(0.5)
        equal(sum("ready" in i.flags for i in d.dump().all("image")), 1, "pictures shown")
        for name, words in ("sheets", "All sheets"), ("pictures", "First"):
            d.key("ctrl+l")
            d.type(site.url + name + ".html\n")
            d.see("words", words)
            d.key("end")
            d.wait(lambda: "loading" not in d.dump().find("page").flags, "the end of the loading")
    finally:
        site.close()


@desktop()
def files(d, tmp):
    os.mkdir(d.home + "/letters")
    open(d.home + "/letters/a.txt", "w").write("alpha\n")
    img.write_png(d.home + "/p.png", 30, 20, bytes(1800))
    d.ctl("run", "files")
    d.see("row", "p.png")
    equal([i.text for i in d.dump().all("row")], ["letters/", "p.png"], "rows")
    d.key("enter")
    row = d.see("row", "a.txt")
    d.click(row)
    d.menu("File", "Copy...")
    d.see("question", "Copy to:")
    d.type("b.txt\n")
    d.see("row", "b.txt")
    equal(open(d.home + "/letters/b.txt").read(), "alpha\n", "the copy")
    d.click(d.see("row", "a.txt"))
    d.key("delete")
    d.see("question", "Delete a.txt?")
    d.click(d.see("button", "Delete"))
    d.gone("row", "a.txt")
    d.menu("File", "Rename...")
    d.type("c.txt\n")
    d.see("row", "c.txt")
    d.menu("File", "New directory...")
    d.type("sub\n")
    d.see("row", "sub/")
    d.key("c")
    d.key("enter")
    d.see("line", "alpha")                                  # the editor
    d.key("alt+f4")
    d.gone("line")
    d.key("backspace")
    d.click(d.see("row", "p.png"))
    d.key("enter")
    d.see("status", re.compile("30x20"))                    # the viewer
    d.key("esc")
    d.gone("picture")
    d.click(d.see("row", "letters/"))
    d.key("delete")
    d.click(d.see("button", "Delete"))
    d.gone("row", "letters/")
    assert not os.path.exists(d.home + "/letters")


@desktop()
def files_asked_about(d, tmp):
    """What is deleted, renamed or copied is what the question names, whatever is chosen meanwhile."""
    os.mkdir(d.home + "/sub")
    for name in "a", "b", "c", "d", "sub/a", "sub/b":
        open(f"{d.home}/{name}", "w").write(name)

    def ask(name, item, question):
        d.click(d.see("row", name))
        d.menu("File", item)
        d.see("question", re.compile(question))
    d.ctl("run", "files")
    ask("a", "Delete", "Delete a")
    d.click(d.see("row", "sub/"))
    d.menu("File", "Copy...")                               # this asks nothing: the question stays
    d.see("label", re.compile("cannot be copied"))
    d.click(d.see("row", "b"))
    d.click(d.see("button", "Delete"))
    d.gone("question")
    d.see("row", "b")
    equal(sorted(os.listdir(d.home)), ["b", "c", "d", "sub"], "files after deleting a")
    ask("b", "Rename...", "New name")
    d.click(d.see("row", "c"))
    d.click(d.see("field", "b"))
    d.key("ctrl+a")
    d.type("new\n")
    d.see("row", "new")
    equal(sorted(os.listdir(d.home)), ["c", "d", "new", "sub"], "files after renaming b")
    ask("d", "Copy...", "Copy to")
    row = d.see("row", "sub/")
    d.click(row)
    d.button(1)
    d.button(0)
    d.see("row", "a")                                       # another directory
    d.click(d.see("field", "d"))
    d.key("ctrl+a")
    d.type("copy\n")
    d.see("row", "copy")
    equal(open(d.home + "/sub/copy").read(), "d", "the copy of d")


@desktop()
def rude_programs(d, tmp):
    """Neither nonsense nor a program that hangs or dies disturbs the server."""
    d.ctl("run", "about")
    d.see("label", "N2D")
    for data in b"\xff" * 64, struct.pack("<8i", 1, 1, 50, 50, 0, 0, 0, 0), struct.pack("<8i", 99, 0, 0, 0, 0, 0, 0, 0), b"abc", b"":
        s = socket.socket(socket.AF_UNIX)
        s.connect(d.dir + "/wm")
        s.sendall(data)
        d.dump()
        s.close()
    s = socket.socket(socket.AF_UNIX)                       # never reads its answers
    s.connect(d.dir + "/wm")
    s.setblocking(False)
    try:
        for _ in range(3000):
            s.sendall(struct.pack("<8i", 7, 0, 0, 0, 0, 0, 0, 0))
    except (BlockingIOError, BrokenPipeError, ConnectionResetError):
        pass
    d.see("label", "N2D")
    s.close()
    assert "unknown command" in d.ctl("nonsense", check=False)
    d.ctl("layout", "es")
    assert "layout es" in d.ctl("dump")


class Client:
    """A program that speaks the protocol of the server by hand (desktop/lib/wmproto.h)"""
    CREATE, BUFFER, DAMAGE, TITLE, DESTROY, CLIP_SET, CLIP_GET, TAKEOVER, DESCRIBE, COMMAND = range(1, 11)

    def __init__(self, d, listen=True):
        self.d, self.sent, self.got, self.listener = d, 0, [], listen
        self.s = socket.socket(socket.AF_UNIX)
        self.s.connect(d.dir + "/wm")
        if listen:
            threading.Thread(target=self.listen, daemon=True).start()

    def send(self, type, win=0, a=0, b=0, c=0, d=0, e=0, payload=b""):
        self.s.sendall(struct.pack("<8i", type, win, a, b, c, d, e, len(payload)) + payload)

    def buffer(self, size):
        """Passes a shared memory object, as tests/desktop/host/compat.c does"""
        with open(f"{self.d.dir}/wm.fds/{os.getpid()}-{self.sent:06}", "wb") as f:
            f.truncate(size)
        self.sent += 1

    def window(self, win, w, h, title, **more):
        self.buffer(w * h * 4)
        self.send(self.CREATE, win, w, h, payload=title.encode(), **more)
        return self.d.see("window", title)

    def listen(self):
        """Keeps what the server says in got, and answers it when it asks what is in the windows"""
        with contextlib.suppress(OSError), self.s.makefile("rb") as f:
            while len(head := f.read(32)) == 32:
                m = struct.unpack("<8i", head)
                self.got.append((m, f.read(m[7])))
                if m[0] == 8:                               # S_DESCRIBE
                    self.send(self.DESCRIBE, m[1], m[2])

    def wait(self, type):
        self.d.wait(lambda: any(m[0] == type for m, _ in self.got), f"message {type}")


@desktop()
def greedy_client(d, tmp):
    """A program asks for the clipboard a thousand times and never reads: it is cut off, not served."""
    def memory():
        return int(re.search(r"VmHWM:\s*(\d+)", open(f"/proc/{d.server.pid}/status").read()).group(1)) // 1024
    c = Client(d, listen=False)
    c.send(c.CLIP_SET, payload=b"x" * (1 << 20))
    d.dump()
    before = memory()
    try:
        c.s.sendall(struct.pack("<8i", c.CLIP_GET, *[0] * 7) * 1000)
        d.dump()
    except (BrokenPipeError, ConnectionResetError):
        pass
    d.dump()
    if memory() - before > 100:
        raise Failure(f"the server took {memory() - before} MiB")


@desktop()
def terminal_and_rude_programs(d, tmp):
    """A program asks without end where the cursor is, and never reads the answers."""
    open(tmp + "/ask.py", "w").write("""
import os, re, sys, tty
tty.setraw(0)
def memory():
    return int(re.search(r"VmRSS:\\s*(\\d+)", open(f"/proc/{os.getppid()}/status").read()).group(1)) // 1024
def ask(n):
    for i in range(n):
        for part in range(16):
            os.write(1, b"\\033[6n" * 1024)
ask(16)
before = memory()
ask(320)
open(sys.argv[1] + "~", "w").write(str(memory() - before))
os.rename(sys.argv[1] + "~", sys.argv[1])
""")
    d.ctl("run", "terminal", "python3", tmp + "/ask.py", tmp + "/grown")
    wait_for(lambda: os.path.exists(tmp + "/grown"), "the end of the questions", 60)
    grown = int(open(tmp + "/grown").read())
    if grown > 8:
        raise Failure(f"the terminal took {grown} MiB for answers that nobody reads")


@desktop()
def paste_stays_a_paste(d, tmp):
    """Text of the clipboard cannot end the marks around it and go on as if it were typed."""
    open(tmp + "/log.py", "w").write("""
import os, sys, tty
tty.setraw(0)
os.write(1, b"\\033[?2004hready")
got = b""
while not got.endswith(b"q"):
    got += os.read(0, 1000)
open(sys.argv[1] + "~", "wb").write(got)
os.rename(sys.argv[1] + "~", sys.argv[1])
""")
    c = Client(d)
    c.send(c.CLIP_SET, payload=b"one\n\033[201~evil\n")
    d.dump()
    d.ctl("run", "terminal", "python3", tmp + "/log.py", tmp + "/got")
    d.see("line", "ready")
    d.key("ctrl+shift+v")
    d.dump()
    d.type("q")
    wait_for(lambda: os.path.exists(tmp + "/got"), "what was pasted")
    got = open(tmp + "/got", "rb").read()
    equal(got, b"\033[200~one\r[201~evil\r\033[201~q", "what the program got")


@desktop()
def nonsense_windows(d, tmp):
    """Sizes and places that no window has; the sanitizer watches the sums"""
    big = 2 ** 31 - 1
    c = Client(d)
    w = c.window(1, 200, 100, "Odd", d=big, e=big)
    for damage in (big, big, big, big), (-big - 1, -big - 1, big, big), (-big, 0, -big, -big), (5, 5, big, 1):
        c.send(c.DAMAGE, 1, *damage)
        d.screen()
    d.click(w.x + w.w - 36, w.y - 12)                       # maximize: it wants to be larger than any screen
    d.wait(lambda: d.dump().find("window").w > 200, "maximized")
    assert d.dump().find("window").w <= 4096
    d.screen()
    # (that a buffer is smaller than it is said to be, our kernel notices in mmap; Linux does not)
    for size in (0, 0), (-1, 1), (5000, 1), (big, big):
        bad = Client(d, listen=False)
        bad.buffer(100)
        bad.send(c.CREATE, 1, *size)
        try:
            assert bad.s.recv(1) == b"", size
        except ConnectionResetError:
            pass
        bad.s.close()
    equal([i.text for i in d.dump().all("window")], ["Odd"], "windows")


@desktop()
def text_from_the_host(d, tmp):
    """N2D_EV_KEY_TEXT: the character comes with the key; positions and shortcuts stay as they are."""
    c = Client(d)
    c.window(1, 200, 100, "Keys")
    down, up, text = 1 << 24, 2 << 24, 6 << 24
    d.events(text | 0xf1, down | 0x33, up | 0x33)                       # n with tilde, where US has ;
    d.events(text, down | 0x34, up | 0x34, down | 0x04, text | 0xe1, down, up, up | 0x04)   # accent, a; composed
    d.events(down | 0xe2, text | ord("@"), down | 0x1f, up | 0x1f, up | 0xe2)       # Option+2
    d.events(down | 0xe0, down | 0xe6, text | 0x20ac, down | 0x08, up | 0x08, up | 0xe6, up | 0xe0)     # AltGr as Ctrl+Alt
    d.events(down | 0xe0, text | ord("a"), down | 0x14, up | 0x14, up | 0xe0)       # Ctrl+A on a French keyboard
    d.events(text | 0x1fffff, down | 0x05, up | 0x05)                   # not a character: ignored
    d.events(text | ord("x"), 3 << 24, down | 0x05, up | 0x05)          # its key never came
    d.dump()
    c.send(c.CLIP_GET)
    c.wait(6)
    keys = [(m[2], m[3], m[4]) for m, _ in c.got if m[0] == 1 and m[5] == 1 and m[2] < 0xe0]
    equal(keys, [(0x33, 0xf1, 0), (0x34, 0, 0), (0x04, ord("a"), 0), (0, 0xe1, 0), (0x1f, ord("@"), 0), (0x08, 0x20ac, 0),
                 (0x14, ord("a"), 2), (0x05, ord("b"), 0), (0x05, ord("b"), 0)], "keys")


@desktop()
def keys_during_takeover(d, tmp):
    """Keys and buttons let go while another program has the screen are not held for ever."""
    c = Client(d)
    w = c.window(1, 200, 100, "Keys")
    other = Client(d)
    d.move(w.x + 20, w.y + 20)
    d.button(1)
    d.events(1 << 24 | 0x28, 1 << 24 | 0xe1)                # Enter and Shift go down, as in a menu
    d.dump()
    other.send(other.TAKEOVER)
    other.wait(7)
    d.events(2 << 24 | 0x28, 2 << 24 | 0xe1, 4 << 24)       # and up, for the other program
    other.s.shutdown(socket.SHUT_RDWR)
    d.see("window", "Keys")
    d.key("enter")
    d.key("a")
    d.dump()
    c.send(c.CLIP_GET)                                      # its answer is the last to come
    c.wait(6)
    got = [m for m, _ in c.got]
    keys = [(m[2], m[3], m[5]) for m in got if m[0] == 1]
    equal(keys[-4:], [(0x28, 10, 1), (0x28, 10, 0), (4, ord("a"), 1), (4, ord("a"), 0)], "keys afterwards")
    equal([m[4] for m in got if m[0] == 2 and m[4] in (1, 2)], [1, 2], "the button")


@desktop()
def fuzz_clients(d, tmp):
    """Programs that send anything, while somebody uses the mouse and the keyboard"""
    rng = random.Random(int(os.environ.get("FUZZ_SEED", 1)))
    clients = []
    odd = [0, 1, 2, 3, 80, 100, 300, 4096, 4097, -1, -2 ** 31, 2 ** 31 - 1, 65536]
    for _ in range(25 * int(os.environ.get("FUZZ_TIMES", 1))):
        try:
            c = Client(d, listen=rng.random() < 0.8)
        except OSError as e:
            raise Failure(f"the server is gone: {e}, {d.server.wait(10)}\n{d.output()}") from None
        try:
            for _ in range(rng.randrange(1, 40)):
                type = rng.choice([1, 1, 1, 2, 2, 3, 3, 3, 4, 5, 6, 7, 9, 10] + [rng.choice(odd + [8])] * (rng.random() < 0.1))
                w, h = rng.randrange(1, 300), rng.randrange(1, 200)
                if type in (1, 2) and rng.random() < 0.95:
                    c.buffer(300 * 200 * 4)                 # always enough: only our mmap refuses what is too small
                args = [w, h] if type in (1, 2) else [rng.choice(odd) for _ in range(2)]
                c.send(type, rng.randrange(4), *args, rng.randrange(4) if type == 1 else rng.choice(odd), rng.choice(odd), rng.choice(odd),
                       rng.choice([b"", b"title", b"\xff\0\n", b"stats", b"dump", b"layout es", bytes(3000)]))
                if rng.random() < 0.3:
                    d.move(rng.randrange(1024), rng.randrange(730))         # not to "Close the desktop"
                    d.events(rng.choice([4 << 24 | 0x100, 4 << 24, 4 << 24, 5 << 24 | 0xff, 1 << 24 | 0x2b, 2 << 24 | 0x2b, 1 << 24 | 0xe2]))
        except (BrokenPipeError, ConnectionResetError):
            pass
        clients.append(c)
        while len(clients) > rng.randrange(6):
            c = clients.pop(rng.randrange(len(clients)))
            with contextlib.suppress(OSError):              # the server may have been faster
                c.s.shutdown(socket.SHUT_RDWR)
        d.events(4 << 24, 2 << 24 | 0xe2, 2 << 24 | 0x2b)
    for c in clients:
        with contextlib.suppress(OSError):
            c.s.shutdown(socket.SHUT_RDWR)
    d.wait(lambda: "screen" in d.ctl("dump"), "the end of the last dump")
    d.wait(lambda: d.screen(), "a picture of the screen")


def main():
    names, failed = sys.argv[2:], 0
    chosen = [t for t in TESTS if not names or t.__name__ in names]
    for t in chosen:
        tmp = tempfile.mkdtemp(prefix="n2desk-test-")
        begun = time.monotonic()
        try:
            t(tmp)
            print(f"ok   {t.__name__} ({time.monotonic() - begun:.1f} s)", flush=True)
        except Exception as e:  # noqa: BLE001: any trouble is a failed test
            failed += 1
            text = str(e) if isinstance(e, Failure) else traceback.format_exc()
            print(f"FAIL {t.__name__}\n    " + text[-4000:].replace("\n", "\n    "), flush=True)
        shutil.rmtree(tmp, ignore_errors=True)
    print(f"desktop, host: {len(chosen) - failed} of {len(chosen)} passed")
    sys.exit(failed > 0)


main()
