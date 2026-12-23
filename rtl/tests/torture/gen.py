#!/usr/bin/env python3
"""Random programs for lock-step comparison: gen.py FIRST_SEED COUNT OUT_DIR writes OUT_DIR/tSEED.S
and the external events OUT_DIR/tSEED.events.

Each program is a set of blocks of random instructions, run in random privilege modes under random page
permissions, delegation and interrupt settings (handler.S), with devices raising interrupts at random times.
Part of the memory accesses go through page tables full of malformed entries, which change while the program
runs. It checks nothing by itself.
"""
import os
import random
import sys

ALU = "add sub sll slt sltu xor srl sra or and mul mulh mulhsu mulhu div divu rem remu".split()
ALUI = "addi slti sltiu xori ori andi".split()
SHIFTI = "slli srli srai".split()
AMO = "amoswap amoadd amoxor amoand amoor amomin amomax amominu amomaxu".split()
READ_CSRS = [
    0x100, 0x104, 0x105, 0x106, 0x10A, 0x140, 0x141, 0x142, 0x143, 0x144, 0x14D, 0x15D, 0x180, 0x300, 0x301,
    0x302, 0x303, 0x304, 0x305, 0x306, 0x30A, 0x310, 0x31A, 0x340, 0x341, 0x342, 0x343, 0x344, 0xB00, 0xB80,
    0xB02, 0xB82, 0xC00, 0xC01, 0xC02, 0xC80, 0xC81, 0xC82, 0xF11, 0xF12, 0xF13, 0xF14, 0xF15,
]
# Writable without taking the ground from under the handlers.
WRITE_CSRS = [
    0x100, 0x104, 0x106, 0x140, 0x141, 0x142, 0x143, 0x144, 0x14D, 0x15D, 0x306, 0x341, 0x342, 0x343,
    0x344, 0xB00, 0xB80, 0xB02, 0xB82, 0x10A, 0x301, 0x310, 0xC00, 0xF11,
]
ODD = [0, 1, 2, 3, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFFE, 0x55555555, 0xFFFF, 0x10000]


ABUSE_VA, ABUSE_LEAF, ABUSE_EXEC, ABUSE_DATA = 0xD0000000, 0x80300000, 0x80310000, 0x80320000    # handler.S
# Pages of the abused range in use: one, those that differ from it in one address bit, and a few more. A TLB of any size
# that leaves a bit out of its index or tag then finds the entry of another page.
LEAF_SLOTS = [5] + [5 ^ 1 << b for b in range(10)] + [0, 0x3FF, 5 ^ 0xC0, 5 ^ 0x300, 5 ^ 0x3C0]
NOWHERE = [0x0B000000, 0x1_0B00_0000, 0x3_8030_0000, 0x2_0000_0000]    # no memory; three are beyond 4 GiB


class Gen:
    def __init__(self, seed):
        self.r = random.Random(seed)
        self.out = []
        self.label = 0

    def dst(self):                      # never the reserved registers
        return self.r.choice([0] + [i for i in range(1, 32) if i not in (8, 9, 26)])

    def src(self):
        return self.r.randrange(32)

    def emit(self, s):
        self.out.append("    " + s)

    # ---- page tables: V=1 R=2 W=4 X=8 U=0x10 G=0x20 A=0x40 D=0x80

    def leaf_flags(self):
        r = self.r
        f = r.choice((0xCF, 0xCF, 0xC7, 0xC3, 0xC9, 0xCB)) | r.choice((0, 0x10)) | r.choice((0, 0, 0x20)) | r.getrandbits(2) << 8
        if r.random() < 0.35:
            f ^= 1 << r.randrange(8)
        return f if f & 0xA or not f & 1 else f | 2

    def pointer_flags(self):
        f = 1 | self.r.choice((0, 0, 0x20, 0x300))
        return f | self.r.choice((0x10, 0x40, 0x80, 0xD0)) if self.r.random() < 0.3 else f

    def root_value(self):
        r = self.r
        k = r.random()
        if k < 0.6:
            return ABUSE_LEAF >> 2 | self.pointer_flags()
        if k < 0.7:                     # a table where there is no memory: access fault
            return r.choice(NOWHERE + [0x10010000]) >> 2 | self.pointer_flags()
        if k < 0.95:                    # superpages, some misaligned, some beyond the end of memory
            base = r.choice((0x80400000, 0x80800000, 0x50000000, 0x0B000000, 0x1_8040_0000))
            low = r.choice((1, 0x200, 0x3FF)) if r.random() < 0.25 else 0
            return base >> 2 | low << 10 | self.leaf_flags()
        return r.choice((0, ABUSE_LEAF >> 2, 0x80400000 >> 2 | 0xCE, 0x80400000 >> 2 | 0xC5, 0x80400000 >> 2 | 0xCD))

    def leaf_value(self):
        r = self.r
        k = r.random()
        if k < 0.55:
            pa = ABUSE_DATA + r.randrange(8) * 0x1000
        elif k < 0.75:
            pa = ABUSE_EXEC + r.randrange(2) * 0x1000
        elif k < 0.83:                  # a pointer at the last level
            return ABUSE_LEAF >> 2 | self.pointer_flags()
        elif k < 0.90:
            pa = r.choice(NOWHERE)
        elif k < 0.97:                  # ROM, SYSINFO, INPUT
            pa = r.choice((0x1000, 0x10010000, 0x10014000))
        else:
            return ABUSE_DATA >> 2 | r.choice((0, 0xCE, 0xC5, 0xD5, 0xCD))
        return pa >> 2 | self.leaf_flags()

    def permission(self):
        """MPRV, MPP, SUM and MXR in all combinations, then an access that depends on them."""
        r = self.r
        bits = r.choice((1 << 18, 1 << 19, 3 << 18))
        csr = "sstatus"
        if r.random() < 0.6:
            csr = "mstatus"
            bits = r.choice((bits, 1 << 17, bits | 1 << 17))
            self.emit(f"li x5, {r.choice((1, 2, 3)) << 11:#x}")
            self.emit("csrc mstatus, x5")
            if r.random() < 0.6:
                bits |= 1 << 11
        self.emit(f"li x5, {bits:#x}")
        self.emit(f"{r.choice(('csrs', 'csrs', 'csrc'))} {csr}, x5")
        for _ in range(r.randrange(1, 4)):
            if r.random() < 0.5:
                self.emit(f"lw x{self.dst()}, {self.address(4)}")
            elif r.random() < 0.6:
                self.emit(f"sw x{self.src()}, {self.address(4)}")
            else:
                self.atomic()

    def call(self):
        """A fetch through the abused tables: a page of returns, or a fault."""
        va = ABUSE_VA | self.r.randrange(16) << 22 | self.r.choice(LEAF_SLOTS) << 12 | self.r.randrange(1024) << 2
        self.emit(f"li x5, {va:#x}")
        self.emit("jalr x1, 0(x5)")

    def events(self):
        r = self.r
        out = []
        for _ in range(120):
            t = r.randrange(2000, 200000)
            k = r.random()
            if k < 0.4:
                e = "text " + "".join(r.choice("abcxyz") for _ in range(r.randrange(1, 5)))
            elif k < 0.7:
                e = f"input {r.randrange(1, 6) << 24 | r.getrandbits(24):#x}"
            else:
                e = "net " + r.randbytes(r.choice((14, 15, 60, r.randrange(14, 200)))).hex()
            out.append((t, e))
        return "".join(f"{t} {e}\n" for t, e in sorted(out))

    def address(self, align):
        """A base register and offset inside the data area, mostly aligned."""
        off = self.r.randrange(-2048, 2048)
        if self.r.random() < 0.95:
            off &= ~(align - 1)
        return f"{off}(x{self.r.choice((8, 9))})"

    def forward(self):
        self.label += 1
        return f"f{self.label}"

    def instruction(self, pending):
        r = self.r
        k = r.random()
        if k < 0.30:
            self.emit(f"{r.choice(ALU)} x{self.dst()}, x{self.src()}, x{self.src()}")
        elif k < 0.40:
            self.emit(f"{r.choice(ALUI)} x{self.dst()}, x{self.src()}, {r.randrange(-2048, 2048)}")
        elif k < 0.44:
            self.emit(f"{r.choice(SHIFTI)} x{self.dst()}, x{self.src()}, {r.randrange(32)}")
        elif k < 0.48:
            v = r.choice(ODD) if r.random() < 0.6 else r.getrandbits(32)
            self.emit(f"li x{self.dst()}, {v:#x}")
        elif k < 0.50:
            self.emit(f"{r.choice(('lui', 'auipc'))} x{self.dst()}, {r.getrandbits(20):#x}")
        elif k < 0.62:
            op, a = r.choice((("lb", 1), ("lbu", 1), ("lh", 2), ("lhu", 2), ("lw", 4), ("lw", 4)))
            self.emit(f"{op} x{self.dst()}, {self.address(a)}")
        elif k < 0.72:
            op, a = r.choice((("sb", 1), ("sh", 2), ("sw", 4)))
            self.emit(f"{op} x{self.src()}, {self.address(a)}")
        elif k < 0.725:
            self.emit(f"{r.choice(('lw', 'lbu', 'lh'))} x{self.dst()}, {r.randrange(-2048, 2048)}(x{self.src()})")
        elif k < 0.79:
            self.atomic()
        elif k < 0.87:
            t = self.forward()
            pending[t] = r.randrange(1, 6)
            op = r.choice("beq bne blt bge bltu bgeu".split())
            self.emit(f"{op} x{self.src()}, x{self.src()}, {t}")
        elif k < 0.89:
            t = self.forward()
            pending[t] = r.randrange(1, 4)
            self.emit(f"jal x{self.dst()}, {t}")
        elif k < 0.90:
            d = self.dst()
            self.emit(f"auipc x{d or 5}, 0")
            self.emit(f"jalr x{self.dst()}, {r.choice((8, 8, 8, 12, 9, 10))}(x{d or 5})")
            self.emit("nop")
        elif k < 0.95:
            self.csr()
        elif k < 0.957:
            self.permission()
        elif k < 0.962:
            self.call()
        elif k < 0.966:
            self.emit("li x5, 0x2000000")
            self.emit("li x6, 1")
            self.emit("sw x6, 0(x5)")
        else:
            self.emit(r.choice((
                "ecall", "ebreak", "ebreak", "ebreak", "wfi", "wfi", "fence", "fence.i", "fence.i", "sfence.vma", "sfence.vma x8, x0", "mret", "sret",
                "wfi", "sret", f".word {r.getrandbits(32):#x}", f".word {r.getrandbits(25) << 7 | 0x33:#x}",
                ".word 0", ".word 0xffffffff")))

    def atomic(self):
        r = self.r
        t = r.choice([5, 6, 7, 10, 11, 12])
        self.emit(f"addi x{t}, x{r.choice((8, 9))}, {r.randrange(-512, 512) * 4 + (r.random() < 0.03)}")
        k = r.random()
        if k < 0.7:
            order = r.choice(("", ".aq", ".rl", ".aqrl"))
            self.emit(f"{r.choice(AMO)}.w{order} x{self.dst()}, x{self.src()}, (x{t})")
        else:
            self.emit(f"lr.w x{self.dst()}, (x{t})")
            if r.random() < 0.3:
                self.instruction_simple()
            self.emit(f"sc.w x{self.dst()}, x{self.src()}, (x{t})")

    def instruction_simple(self):
        self.emit(f"{self.r.choice(ALU)} x{self.dst()}, x{self.src()}, x{self.src()}")

    def csr(self):
        r = self.r
        if r.random() < 0.5:
            n = r.choice(READ_CSRS) if r.random() < 0.95 else r.randrange(4096)
            self.emit(f"{r.choice(('csrrs', 'csrrc'))} x{self.dst()}, {n:#x}, x0")
        else:
            op = r.choice(("csrrw", "csrrs", "csrrc"))
            n = r.choice(WRITE_CSRS)
            if r.random() < 0.5:
                self.emit(f"{op} x{self.dst()}, {n:#x}, x{self.src()}")
            else:
                self.emit(f"{op}i x{self.dst()}, {n:#x}, {r.randrange(32)}")

    def block(self, i):
        self.out.append(f"b{i}:")
        pending = {}
        for _ in range(self.r.randrange(10, 60)):
            self.instruction(pending)
            for t in list(pending):
                pending[t] -= 1
                if pending[t] == 0:
                    self.out.append(f"{t}:")
                    del pending[t]
        for t in pending:
            self.out.append(f"{t}:")
        self.emit("ecall")

    def program(self):
        r = self.r
        n = 64
        defs = {
            "INIT_MEDELEG": hex(r.choice((0, 0xFFFF, r.getrandbits(16)))),
            "INIT_MIDELEG": hex(r.choice((0, 0x222, r.getrandbits(12) & 0x222))),
            "INIT_SCOUNTEREN": r.randrange(8),
            "INIT_STCE": hex(r.randrange(2) << 31),
            "INIT_SEED": hex(r.randrange(1, 1 << 32)),
            "MAX_EXCEPTIONS": 1000,
            "N_BLOCKS": n,
            "ROOT_VALUES": ".word " + ", ".join(hex(self.root_value()) for _ in range(64)),
            "LEAF_SLOTS": ".half " + ", ".join(map(str, LEAF_SLOTS)),
            "LEAF_VALUES": ".word " + ", ".join(hex(self.leaf_value()) for _ in range(64)),
            "PTE_FLAGS": ".byte " + ", ".join(
                hex(r.getrandbits(8) if r.random() < 0.4 else r.choice((0xC7, 0xD7, 0xCF, 0xDF))) for _ in range(64)),
        }
        for i in range(n):
            self.block(i)
        head = "".join(f"#define {k} {v}\n" for k, v in defs.items())
        table = "    .section .rodata\n    .balign 4\nblocks:\n" + "".join(f"    .word b{i}\n" for i in range(n))
        return head + '#include "handler.S"\n    .text\n' + "\n".join(self.out) + "\n" + table


def main():
    first, count, out = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3]
    os.makedirs(out, exist_ok=True)
    for seed in range(first, first + count):
        with open(f"{out}/t{seed}.S", "w") as f:
            g = Gen(seed)
            f.write(g.program())
        with open(f"{out}/t{seed}.events", "w") as f:
            f.write(g.events())


main()
