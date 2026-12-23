"""Writes the 8-sector disk image devices.c expects: word i is i * 0x01010101 + 7."""
import struct
import sys

words = [(i * 0x01010101 + 7) & 0xFFFFFFFF for i in range(1024)]
with open(sys.argv[1], "wb") as f:
    f.write(struct.pack("<1024I", *words))
