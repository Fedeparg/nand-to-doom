#!/usr/bin/env python3
"""Random programs for the comparison with QEMU: gen.py FIRST_SEED COUNT OUT_DIR writes OUT_DIR/rSEED.S.

A program is a list of blocks. Each block sets up delegation, interrupt enables and pending bits,
translation, counter enables and mstatus, then runs random instructions in a random mode: valid and
invalid RV32IMA, CSR accesses, xRET, loads/stores/atomics/jumps through randomly damaged page tables,
page-table edits followed by the sfence.vma they need. The handlers in rt.S log every trap with a
checksum of the registers.

Left out on purpose, because the contract and QEMU legitimately differ there (MACHINE.md 1, 2, 8):
misaligned accesses, values of counters and of misa/marchid/mvendorid/mimpid, waiting in WFI, WARL
fields wider in QEMU (ASID, counter enables above bit 2, medeleg/mideleg bits of other extensions),
the order of several pending interrupts for the same mode (QEMU takes the lowest number; the spec's
order is tested in crates/emu/tests), STIP across a change of STCE or, with STCE = 0,
a write to stimecmp (QEMU clears the software bit), AMOs to pages that can be read but not written and
have no memory behind (QEMU reads first), ebreak (tval), non-zero writes to menvcfg/senvcfg, SC to an address that faults.
"""
import os, random, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
L = {m[1]: int(m[2], 16) for m in re.finditer(r"#define (\w+)\s+(0x\w+)", open(f"{HERE}/layout.h").read())}
WINA, WINB, NONLEAF, SUPER, BADTAB = 0x08000000, 0x08400000, 0x08800000, 0x08C00000, 0x0A000000
USER = 0x0B800000                           # all of the program again, for U mode
ALIAS = USER - 0x80000000
SATP = 1 << 31 | L["ROOT"] >> 12
UNMAPPED = 0x0B000000                       # like every window here, no device on either machine
ALU = "add sub sll slt sltu xor srl sra or and mul mulh mulhsu mulhu div divu rem remu".split()
ALUI = "addi slti sltiu xori ori andi".split()
AMOS = "amoswap amoadd amoxor amoand amoor amomin amomax amominu amomaxu".split()
ODD = [0, 1, 2, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFFE, 0x55555555, 31, 32]
# CSR -> (bits that may be written, is the value comparable)
ALL = 0xFFFFFFFF
CSRS = {
    0x100: (0x000C0122, 1), 0x104: (0x222, 1), 0x106: (7, 1), 0x10A: (0, 0), 0x140: (ALL, 1), 0x141: (~3 & ALL, 1),
    0x142: (0x8000000F, 1), 0x143: (ALL, 1), 0x144: (0x222, 1), 0x180: (None, 1), 0x14D: (None, 0), 0x15D: (None, 0),
    0x300: (0x000C01A0, 1), 0x301: (0, 0), 0x302: (None, 1), 0x303: (None, 1), 0x304: (0xAAA, 1), 0x305: (None, 1),
    0x105: (None, 1), 0x306: (7, 1), 0x30A: (0, 0), 0x31A: (1 << 31, 1), 0x310: (0, 1), 0x340: (ALL, 1),
    0x341: (~3 & ALL, 1), 0x342: (0x8000000F, 1), 0x343: (ALL, 1), 0x344: (0x222, 1), 0xB00: (ALL, 0), 0xB80: (ALL, 0),
    0xB02: (ALL, 0), 0xB82: (ALL, 0), 0xC00: (ALL, 0), 0xC01: (ALL, 0), 0xC02: (ALL, 0), 0xC80: (ALL, 0),
    0xC81: (ALL, 0), 0xC82: (ALL, 0), 0xF11: (ALL, 0), 0xF12: (ALL, 0), 0xF13: (ALL, 0), 0xF14: (ALL, 1),
    0xF15: (ALL, 1), 0x3A0: (0, 0), 0x3B0: (0, 0), 0x001: (0, 0), 0x003: (0, 0), 0x200: (0, 0), 0x800: (0, 0), 0x5C0: (0, 0),
}


class Gen:
    def __init__(self, seed):
        self.r = random.Random(seed)
        self.out = []
        self.labels = 0

    def e(self, *lines):
        self.out += ["    " + s for s in lines]

    def reg(self):
        return self.r.randrange(16)

    def word(self):
        return self.r.choice(ODD) if self.r.random() < 0.3 else self.r.getrandbits(32)

    def label(self):
        self.labels += 1
        return f"L{self.labels}"

    # ---- page tables

    def flags(self):
        """Mostly usable leaves with some damage."""
        r = self.r
        f = r.choice([0xCF, 0xC7, 0xC3, 0xC9, 0xCB, 0xCF, 0xCF]) | (0x10 if r.random() < 0.5 else 0) | r.getrandbits(3) << 8 & 0x300
        if r.random() < 0.25:
            f ^= 1 << r.randrange(8)
        return f | (0x20 if r.random() < 0.3 else 0)

    def leaf(self, pages):
        r = self.r
        pa = r.choice(pages)
        if r.random() < 0.06:
            pa = r.choice([UNMAPPED, 0x1_0B00_0000])
            return pa >> 12 << 10 | 0xC7 | r.randrange(2) << 4
        return pa >> 12 << 10 | self.flags()

    def tables(self):
        r = self.r
        data = [L["DATA"] + 0x1000 * i for i in range(8)]
        code = [L["EXEC"], L["EXEC"] + 0x1000]
        p = [(L["TABA"] + 4 * i, self.leaf(data)) for i in range(16)]
        p += [(L["TABB"] + 4 * i, self.leaf(code)) for i in range(16)]
        root = lambda va, pte: p.append((L["ROOT"] + (va >> 22) * 4, pte))
        root(0x80000000, 0x80000000 >> 2 | 0xCF)
        root(USER, 0x80000000 >> 2 | 0xDF)
        root(WINA, L["TABA"] >> 2 | 1)
        root(WINB, L["TABB"] >> 2 | 1)
        # pointer with reserved bits: D, A or U make it invalid; G and RSW do not
        root(NONLEAF, L["TABA"] >> 2 | 1 | r.choice([0, 0x10, 0x40, 0x80, 0xD0, 0x20, 0x300, 0x320]))
        for i in range(5):
            f = self.flags()
            if f & 0xE == 0:
                f |= 2                      # or it would be a pointer into the code
            ppn = 0x80000000 >> 12 | (r.choice([1, 0x200, 0x3FF]) if r.random() < 0.3 else 0)
            root(SUPER + (i << 22), ppn << 10 | f)
        root(BADTAB, UNMAPPED >> 2 | 1)
        root(BADTAB + 0x400000, 0x1_0B00_0000 >> 2 | 1)
        return p

    # ---- instructions

    def address(self):
        """Loads x25 with an aligned address, whose offset part is returned."""
        r = self.r
        k = r.random()
        off = r.randrange(-512, 512) * 4
        if k < 0.35:
            self.e(f"mv x25, x30")
            return off
        off = r.randrange(0, 1024) * 4
        if k < 0.65:
            a = r.choice([WINA, WINA, NONLEAF]) + r.randrange(16) * 0x1000
        elif k < 0.85:
            a = SUPER + (r.randrange(5) << 22) + 0x200000 + r.randrange(8) * 0x1000
        elif k < 0.90:
            a = BADTAB + (r.randrange(2) << 22)
        elif k < 0.95:
            a = UNMAPPED + 0x400000
        else:
            a = L["DATA"] + ALIAS
        a += off
        low = r.randrange(-512, 512) * 4
        self.e(f"li x25, {a - low & ALL:#x}")
        return low

    def memory(self, mode):
        r = self.r
        k = r.random()
        off = self.address()
        if k < 0.4:
            op, size = r.choice([("lb", 1), ("lbu", 1), ("lh", 2), ("lhu", 2), ("lw", 4)])
            self.e(f"{op} x{self.reg()}, {min(off + r.randrange(0, 4, size), 2047)}(x25)")
        elif k < 0.7:
            op, size = r.choice([("sb", 1), ("sh", 2), ("sw", 4)])
            self.e(f"{op} x{self.reg()}, {min(off + r.randrange(0, 4, size), 2047)}(x25)")
        else:
            self.e(f"addi x25, x25, {off}")
            if k < 0.85 and r.random() < 0.8:
                self.e(f"{r.choice(AMOS)}.w x{self.reg()}, x{self.reg()}, (x25)")
            elif k < 0.88:
                self.e(f"lr.w x{self.reg()}, (x25)")
            else:
                # Only where stores work: without a reservation QEMU does not look at the address.
                if mode == 3:
                    self.e("csrc mstatus, x29")
                self.e(f"addi x25, x30, {r.randrange(-512, 510) * 4}")
                if r.random() < 0.8:
                    self.e(f"lr.w x{self.reg()}, (x25)")
                if r.random() < 0.3:
                    self.e(r.choice([f"addi x{self.reg()}, x{self.reg()}, 1", "ecall", "addi x25, x25, 4", "lw x3, 0(x25)"]))
                self.e(f"sc.w x{self.reg()}, x{self.reg()}, (x25)")
                if r.random() < 0.3:
                    self.e(f"sc.w x{self.reg()}, x{self.reg()}, (x25)")

    def jump(self):
        r = self.r
        k = r.random()
        if k < 0.45:
            to = self.label()
            self.e(r.choice([f"{r.choice('beq bne blt bge bltu bgeu'.split())} x{self.reg()}, x{self.reg()}, {to}", f"jal x{self.reg()}, {to}"]))
            for _ in range(r.randrange(3)):
                self.e(f"addi x{self.reg()}, x{self.reg()}, {r.randrange(-99, 99)}")
            self.out.append(to + ":")
        elif k < 0.55:                      # misaligned targets
            b = r.randrange(-512, 512) * 4 + 2 & 0x1FFE
            imm = (b >> 12 & 1) << 31 | (b >> 5 & 0x3F) << 25 | (b >> 1 & 15) << 8 | (b >> 11 & 1) << 7
            rr = self.reg() << 15 | self.reg() << 20
            self.e(f".word {imm | rr | r.choice([0, 1, 4, 5, 6, 7]) << 12 | 0x63:#x}" if r.random() < 0.5 and self.no_branch_escape(rr) else
                   f".word {(1 << 21) | self.reg() << 7 | 0x6F:#x}")
        elif k < 0.6:
            self.e(f"li x25, {self.word() & ~3 | 2:#x}", f"jalr x{self.reg()}, {r.choice([0, 1])}(x25)")
        else:                               # to a page of returns, or to a fault; both come back through x1
            a = r.choice([WINB + r.randrange(16) * 0x1000, L["EXEC"], L["EXEC"] + ALIAS, BADTAB, UNMAPPED + 0x400000])
            self.e(f"li x25, {a + r.randrange(1024) * 4:#x}", f"jalr x1, {r.choice([0, 0, 1])}(x25)")

    def no_branch_escape(self, _):
        return True                         # taken or not, a branch to a misaligned target goes nowhere

    def illegal(self):
        r = self.r
        rnd = r.getrandbits(32) & ~0x707F
        f = lambda op, f3, w=rnd: w & ~0x707F & ALL | f3 << 12 | op
        f7 = lambda v: rnd & 0x01FFFFFF | v << 25
        w = r.choice([
            0, ALL, f(0x63, r.choice([2, 3])), f(0x03, r.choice([3, 6, 7])), f(0x23, r.randrange(3, 8)),
            f(0x2F, r.choice([0, 1, 3, 4, 5, 6, 7])), f(0x2F, 2, rnd & 0x07FFFFFF | r.choice([5, 6, 7, 9, 31]) << 27),
            f(0x2F, 2, rnd & 0x060FFFFF | 1 << 20 | 2 << 27), f(0x33, r.randrange(8), f7(r.choice([2, 3, 0x21, 0x40, 0x7F]))),
            f(0x33, r.choice([1, 2, 3, 4, 6, 7]), f7(0x20)), f(0x13, 1, f7(r.choice([1, 0x20, 0x40]))), f(0x13, 5, f7(r.choice([1, 0x21, 0x60]))),
            f(0x67, r.randrange(1, 8)), f(0x0F, r.randrange(3, 8)), f(0x73, 4), 0x00200073, 0x10200173, 0x30200873, 0x10500F73, 0x70200073,
            f(0x1B, 0), f(0x3B, 0), f(0x07, 2), f(0x27, 2), f(0x53, 0), 0x12000873 | 1 << 7,
        ])
        self.e(f".word {w:#x}")

    def csr(self, mode):
        r = self.r
        n = r.choice(list(CSRS))
        mask, comparable = CSRS[n]
        if n in (0x104, 0x304):
            mask = self.enabled
        rd = self.reg() if comparable else 0
        need = n >> 8 & 3
        k = r.random()
        if n in (0x31A, 0x14D, 0x15D) and mode == 3 and k > 0.5:
            return self.stce()
        if n == 0x31A:
            mask = 0
        if mask is None and mode >= need and not (n == 0x180 and mode == 1 and r.random() < 0.7):
            # Moving these under the handlers' feet is for the block set-up.
            if n in (0x302, 0x303) or k < 0.5:
                self.e(f"csrrs x{rd}, {n:#x}, x0")
            elif n in (0x105, 0x305):
                self.e(f"csrrs x{rd}, {n:#x}, x0", f"csrrsi x0, {n:#x}, 1", f"csrrs x{rd}, {n:#x}, x0")
            elif n == 0x180:
                self.e(f"li x26, {r.choice([0, SATP]):#x}", f"csrrw x{rd}, satp, x26")
            else:
                self.e(f"li x26, -1", f"csrrw x0, {n:#x}, x26")
            return
        if mask is None:
            mask = 0
            if n == 0x180:
                self.e(f"li x26, {r.choice([0, SATP]):#x}", f"csrrw x{rd}, satp, x26")
                return
        if k < 0.35 or (mask == 0 and need <= mode):
            self.e(f"csrrs x{rd}, {n:#x}, x0")
        elif k < 0.85:
            self.e(f"li x26, {self.word() & mask:#x}", f"{r.choice(['csrrs', 'csrrc'] + ['csrrw'] * 2)} x{rd}, {n:#x}, x26")
        else:
            self.e(f"{r.choice(['csrrsi', 'csrrci', 'csrrwi'])} x{rd}, {n:#x}, {r.getrandbits(5) & mask}")

    def stce(self):
        """Who drives STIP, from a clean state: no bit left behind, and no deadline near."""
        self.e("csrw mip, x0", f"li x26, {self.r.randrange(2) << 31:#x}", "csrw 0x31a, x26", "li x26, -1", "csrw 0x14d, x26", "csrw 0x15d, x26")

    def system(self, mode, quiet, tw):
        r = self.r
        k = r.random()
        if k < 0.3:
            self.e("ecall")
        elif k < 0.45:
            self.e(r.choice(["sfence.vma", "sfence.vma x25, x0", "sfence.vma x25, x3", "fence", "fence.i", "fence r,w", ".word 0x8330000f"]))
        elif k < 0.5:
            if mode == 0 or (mode == 1 and tw):
                # Never the last word of a page: QEMU 10 reports a wrong mepc there.
                self.e(".balign 8", "wfi")
        elif k < 0.6:
            if mode < 3:
                self.e("mret")
            if mode < 1:
                self.e("sret")
        elif quiet and mode > 0:            # xRET to the next instruction, staying in S or M (or going to S)
            x, spp = ("m", 3 << 11) if mode == 3 and r.random() < 0.6 else ("s", 1 << 8)
            to = self.label()
            self.e(f"li x25, {spp | r.choice([0, 0x20, 0x80, 0x20000]):#x}", f"csrs {x}status, x25", f"lla x26, {to}", f"csrw {x}epc, x26", f"{x}ret")
            self.out.append(to + ":")
            return x == "s"
        return False

    def machine_only(self):
        """Edits of mstatus and of the page tables."""
        r = self.r
        if r.random() < 0.5:
            bits = r.choice([1 << 17, 1 << 17 | 1 << 11, 1 << 18, 1 << 19, 3 << 11, 1 << 11, 1 << 8])
            op = r.choice(["csrrs", "csrrc"])
            self.e(f"li x26, {bits:#x}", f"{op} x{self.reg()}, mstatus, x26")
        else:
            i = r.randrange(16)
            pte = self.leaf([L["DATA"] + 0x1000 * i for i in range(8)])
            self.e("csrc mstatus, x29", f"li x25, {L['TABA'] + 4 * i:#x}", f"li x26, {pte:#x}", "sw x26, 0(x25)")
            if r.random() < 0.3:
                self.e("sfence.vma")
            else:
                for w in (WINA, NONLEAF):
                    self.e(f"li x25, {w + i * 0x1000 + r.randrange(4096):#x}", "sfence.vma x25, x0")

    def block(self, i):
        r = self.r
        mode = r.choice([0, 1, 1, 3])
        paged = r.random() < 0.8
        tsr, tw = r.random() < 0.2, r.random() < 0.3
        quiet = r.random() < 0.6            # no interrupts
        status = mode << 11 | r.getrandbits(32) & 0x001C01A2 | tsr << 22 | tw << 21
        deleg = (0, 0) if tsr else (r.getrandbits(32) & 0xB1FF & ~1 << 0, r.getrandbits(32) & 0x222)
        w = lambda csr, v: self.e(f"li x26, {v:#x}", f"csrw {csr:#x}, x26")
        self.out.append(f".balign 4\nB{i}:")
        w(0x305, 0)                         # replaced just below
        self.out.pop(); self.out.pop()
        self.e(f"la x26, m_trap+{r.randrange(2)}", "csrw mtvec, x26", f"la x26, s_trap+{r.randrange(2)}", "csrw stvec, x26")
        w(0x302, deleg[0]); w(0x303, deleg[1])
        w(0x304, 0)
        self.stce()
        w(0x344, r.getrandbits(32) & 0x222)
        # At most one interrupt for each mode.
        self.enabled = 0
        for bits in (0x222 & deleg[1], 0x222 & ~deleg[1]):
            bits = [b for b in (2, 0x20, 0x200) if b & bits]
            if bits and not quiet:
                self.enabled |= r.choice(bits)
        w(0x304, self.enabled)
        w(0x306, r.randrange(8)); w(0x106, r.randrange(8))
        w(0x180, SATP if paged else 0)
        self.e("sfence.vma")
        alias = ALIAS if mode == 0 and paged else 0
        self.e(f"li x30, {L['DATA'] + 0x800 + alias:#x}")
        w(0x300, status)
        self.e(f"la x26, body{i}", f"li x25, {alias & ALL:#x}", "add x26, x26, x25", "csrw mepc, x26", "mret", f"body{i}:")
        now = mode
        for _ in range(r.randrange(20, 60)):
            k = r.random()
            if k < 0.30:
                if r.random() < 0.6:
                    self.e(f"{r.choice(ALU)} x{self.reg()}, x{self.reg()}, x{self.reg()}")
                elif r.random() < 0.5:
                    self.e(f"{r.choice(ALUI)} x{self.reg()}, x{self.reg()}, {r.randrange(-2048, 2048)}")
                elif r.random() < 0.5:
                    self.e(f"{r.choice(['slli', 'srli', 'srai'])} x{self.reg()}, x{self.reg()}, {r.randrange(32)}")
                else:
                    self.e(f"li x{self.reg()}, {self.word():#x}")
            elif k < 0.60:
                self.memory(now)
            elif k < 0.68:
                self.jump()
            elif k < 0.72:
                self.illegal()
            elif k < 0.88:
                self.csr(now)
            elif k < 0.94 or now != 3:
                if self.system(now, quiet and not (now == 1 and tsr), tw):
                    now = 1
            else:
                self.machine_only()
        self.e("li x27, 0x5a", "ecall")

    def program(self):
        n = 25
        self.out.append('#include "layout.h"\n.text\n.globl program, ptes')
        self.out.append("program:\n    la x26, blocks\n    sw x26, 136(x31)")
        for i in range(1, 16):
            self.e(f"li x{i}, {self.word():#x}")
        self.e("li x27, 0x5a", "ecall")
        for i in range(n):
            self.block(i)
        self.out.append(".balign 4\nblocks:")
        self.e(*[f".word B{i}" for i in range(n)], ".word finish")
        self.out.append("ptes:")
        self.e(*[f".word {a:#x}, {v:#x}" for a, v in self.tables()], ".word 0, 0")
        return "\n".join(self.out) + "\n"


if __name__ == "__main__":
    first, count, out = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3]
    os.makedirs(out, exist_ok=True)
    for seed in range(first, first + count):
        with open(f"{out}/r{seed}.S", "w") as f:
            f.write(Gen(seed).program())
