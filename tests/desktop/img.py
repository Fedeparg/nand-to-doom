"""PNG and PPM without external modules."""
import struct, zlib


def read_ppm(path):
    data = open(path, "rb").read()
    fields, at = [], 0
    while len(fields) < 4:
        end = at
        while data[end] not in b" \t\r\n":
            end += 1
        fields.append(data[at:end])
        at = end + 1
    if fields[0] != b"P6" or fields[3] != b"255":
        raise ValueError(f"{path}: not a P6 file")
    w, h = int(fields[1]), int(fields[2])
    return w, h, data[at:at + w * h * 3]


def write_png(path, w, h, rgb):
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    colours = {}
    for i in range(0, len(rgb), 3):
        c = rgb[i:i + 3]
        if c not in colours:
            if len(colours) == 256:
                colours = None
                break
            colours[c] = len(colours)
    stride = w * 3
    if colours:                             # palette: much smaller
        idx = bytes(colours[rgb[i:i + 3]] for i in range(0, len(rgb), 3))
        raw = b"".join(b"\0" + idx[y * w:(y + 1) * w] for y in range(h))
        extra, kind = chunk(b"PLTE", b"".join(colours)), 3
    else:
        rows, prev = [], bytes(stride)
        for y in range(h):                  # the "up" filter suits gradients
            row = rgb[y * stride:(y + 1) * stride]
            rows.append(b"\2" + bytes((a - b) & 255 for a, b in zip(row, prev)))
            prev = row
        raw, extra, kind = b"".join(rows), b"", 2
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, kind, 0, 0, 0)) + extra +
                chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def read_png(path):
    """Only what write_png makes."""
    data, at, body, plte = open(path, "rb").read(), 8, b"", None
    while at < len(data):
        n, kind = struct.unpack(">I4s", data[at:at + 8])
        chunk = data[at + 8:at + 8 + n]
        at += 12 + n
        if kind == b"IHDR":
            w, h, _, colour = struct.unpack(">IIBB", chunk[:10])
        elif kind == b"PLTE":
            plte = [chunk[i:i + 3] for i in range(0, n, 3)]
        elif kind == b"IDAT":
            body += chunk
    raw, stride = zlib.decompress(body), w if colour == 3 else w * 3
    if colour == 3:
        return w, h, b"".join(plte[p] for y in range(h) for p in raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
    rows, prev = [], bytes(stride)
    for y in range(h):
        prev = bytes((a + b) & 255 for a, b in zip(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)], prev))
        rows.append(prev)
    return w, h, b"".join(rows)


def crop(w, rgb, x, y, cw, ch):
    return b"".join(rgb[((y + r) * w + x) * 3:((y + r) * w + x + cw) * 3] for r in range(ch))


if __name__ == "__main__":
    import sys
    write_png(sys.argv[2], *read_ppm(sys.argv[1]))
