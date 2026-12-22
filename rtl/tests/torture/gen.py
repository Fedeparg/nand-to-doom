#!/usr/bin/env python3
"""Random programs for lock-step comparison: gen.py FIRST_SEED COUNT OUT_DIR writes OUT_DIR/tSEED.S.

Each program is a set of blocks of random instructions, run in random privilege modes under random page
permissions, delegation and interrupt settings (handler.S). It checks nothing by itself.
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
    0x100, 0x104, 0x106, 0x140, 0x141, 0x142, 0x143, 0x144, 0x14D, 0x15D, 0x304, 0x306, 0x341, 0x342, 0x343,
    0x344, 0xB00, 0xB80, 0xB02, 0xB82, 0x10A, 0x301, 0x310, 0xC00, 0xF11,
]
ODD = [0, 1, 2, 3, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFFE, 0x55555555, 0xFFFF, 0x10000]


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
        elif k < 0.955:
            # M-mode accesses through another mode's eyes
            self.emit(f"li x5, {0x20000 | r.randrange(4) << 11:#x}")
            self.emit("csrs mstatus, x5")
        elif k < 0.96:
            self.emit("li x5, 0x2000000")
            self.emit("li x6, 1")
            self.emit("sw x6, 0(x5)")
        else:
            self.emit(r.choice((
                "ecall", "ebreak", "fence", "fence.i", "fence.i", "sfence.vma", "sfence.vma x8, x0", "mret", "sret",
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
            f.write(Gen(seed).program())


main()
