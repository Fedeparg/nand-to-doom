#!/usr/bin/env python3
"""Draws nand.png, the picture of pictures.html: the symbol of a NAND gate. nand.py OUT"""
import struct
import sys
import zlib

W, H, S = 200, 120, 4       # S x S samples in each pixel


def inside(x, y):
    """0 paper, 1 line, 2 gate"""
    def body(d):
        return (50 - d <= x <= 95 and 20 - d <= y <= 100 + d) or (x > 95 and (x - 95) ** 2 + (y - 60) ** 2 <= (40 + d) ** 2)
    ring = ((x - 144) ** 2 + (y - 60) ** 2) ** 0.5
    if body(0):
        return 2
    if body(3) or 6 <= ring <= 9 or (abs(y - 60) <= 1.5 and x > 153) or (x < 50 and min(abs(y - 40), abs(y - 80)) <= 1.5):
        return 1
    return 0


COLOURS = (244, 247, 249), (35, 60, 80), (217, 106, 43)
rows = b""
for py in range(H):
    rows += b"\0"
    for px in range(W):
        dots = [COLOURS[inside(px + (i + .5) / S, py + (j + .5) / S)] for i in range(S) for j in range(S)]
        rows += bytes(sum(d[c] for d in dots) // len(dots) for c in range(3))


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


open(sys.argv[1], "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)) +
                              chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))
