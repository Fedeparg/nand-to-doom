#!/usr/bin/env python3
"""Flat images for `n2d-chip --stats`: endless loops whose instructions are all of one kind. usage: micro.py DIR

  alu alu2 load store mul   512 instructions of that kind; mixS: 1 in 10 a store, mixL: 1 in 5 a load
  walk8 walk64              S mode with paging: a load to another page every 20 instructions, over 8 or 64 pages
"""
import random, struct, sys

R = lambda f7, rs2, rs1, f3, rd, op=0x33: f7 << 25 | rs2 << 20 | rs1 << 15 | f3 << 12 | rd << 7 | op
I = lambda imm, rs1, f3, rd, op=0x13: (imm & 0xfff) << 20 | rs1 << 15 | f3 << 12 | rd << 7 | op
S = lambda imm, rs2, rs1, f3: (imm >> 5 & 127) << 25 | rs2 << 20 | rs1 << 15 | f3 << 12 | (imm & 31) << 7 | 0x23
J = lambda imm: (imm >> 20 & 1) << 31 | (imm >> 1 & 1023) << 21 | (imm >> 11 & 1) << 20 | (imm >> 12 & 255) << 12 | 0x6f
LUI = lambda rd, v: v & 0xfffff000 | rd << 7 | 0x37
CSRW = lambda csr, rs: csr << 20 | rs << 15 | 1 << 12 | 0x73
DATA = range(10, 30)                                       # registers with random values


def li(rd, v):
    return [LUI(rd, v + 0x800), I(v, rd, 0, rd)]


def words(code):
    return b"".join(struct.pack("<I", w & 0xffffffff) for w in code)


def one_kind(r, kinds):
    reg = lambda: r.randrange(10, 30)

    def alu():
        if r.random() < .5:
            f = r.choice((0, 5))
            return R(r.choice((0, 0x20)) if f == 0 else 0, reg(), reg(), f, reg())
        return I(r.randrange(-2048, 2048), reg(), r.choice((0, 4, 6)), reg())
    make = {"alu": alu, "load": lambda: I(r.randrange(512) * 4, 8, 2, reg(), 3),
            "store": lambda: S(r.randrange(512) * 4, reg(), 8, 2), "mul": lambda: R(1, reg(), reg(), 0, reg())}
    code = [LUI(8, 0x80010000)]
    for x in DATA:
        code += [LUI(x, r.getrandbits(20) << 12), I(r.randrange(-2048, 2048), x, 0, x)]
    code += [S(i * 4 & 2047, 10 + i % 20, 8, 2) for i in range(512)]
    body = [make[r.choice(kinds)]() for _ in range(512)]
    return words(code + body + [J(-4 * len(body))])


def walks(r, pages):
    reg = lambda: r.randrange(10, 30)
    alu = lambda: R(0, reg(), reg(), r.choice((0, 4, 6, 7)), reg())
    load = lambda: I(r.randrange(512) * 4, 8, 2, reg(), 3)
    # satp, sfence.vma, mstatus.MPP = S, mepc = the loop
    code = li(1, 0x80080010) + [CSRW(0x180, 1), 0x12000073] + li(1, 0x800) + [CSRW(0x300, 1)] + li(1, 0x80001000) + [CSRW(0x341, 1)]
    code += li(5, 0x40000000) + li(6, (pages - 1) << 12) + li(7, 0) + li(9, 0x1000)
    for x in DATA:
        code += li(x, r.getrandbits(32))
    code += [0x30200073]                                   # mret
    body = []
    for _ in range(40):
        body += [R(0, 9, 7, 0, 7), R(0, 6, 7, 7, 7), R(0, 7, 5, 0, 8)]     # x8 = next page
        rest = [load() for _ in range(4)] + [alu() for _ in range(12)]
        r.shuffle(rest)
        body += [load()] + rest
    image = bytearray(0x12000)

    def put(at, data):
        image[at:at + len(data)] = data
    pte = lambda pa, flags: pa >> 12 << 10 | flags
    put(0, words(code))
    put(0x1000, words(body + [J(-4 * len(body))]))
    put(0x10000 + 4 * 0x200, words([pte(0x80000000, 0xcf)]))               # code: a superpage
    put(0x10000 + 4 * 0x100, words([pte(0x80011000, 0x01)]))
    put(0x11000, words(pte(0x80100000 + p * 4096, 0xc7) for p in range(pages)))
    return image


if len(sys.argv) != 2:
    sys.exit(__doc__)
r1, r2 = random.Random(1), random.Random(2)
images = {name: one_kind(r1, kinds) for name, kinds in (
    ("alu", ["alu"]), ("load", ["load"]), ("store", ["store"]), ("mul", ["mul"]),
    ("mixS", ["alu"] * 9 + ["store"]), ("mixL", ["alu"] * 8 + ["load"] * 2), ("alu2", ["alu"]))}
images |= {f"walk{n}": walks(r2, n) for n in (8, 64)}
for name, data in images.items():
    with open(f"{sys.argv[1]}/{name}.bin", "wb") as f:
        f.write(data)
