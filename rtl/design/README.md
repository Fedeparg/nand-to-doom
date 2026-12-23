# Experiments behind `docs/design/chip-write-buffer.md`

Nothing here is part of the chip. These are the tools and prototypes with which the numbers of the design document were
obtained, kept so that they can be repeated. **The prototypes ran in lock-step only for the short runs listed in the
document: starting points, not changes ready to merge.**

| | |
|---|---|
| `write-buffer.patch` | four stores waiting in `MainMemory` when `RAM_LATENCY` > 0 |
| `store-port.patch` | stores to RAM and framebuffer take one cycle, through a port of their own. **Only for `RAM_LATENCY` = 0**: with a slow RAM the stores of that port are lost |
| `tlb64.patch` | 64 + 64 TLB entries instead of 16 + 16. In the chip since December 2026 |
| `try` | makes a copy of the chip with one of them |
| `cpi-model.c` | cycles per instruction of 30 configurations, from a trace of the emulator |
| `micro.py` | endless loops of one kind of instruction, to see what a cycle of each costs the simulator |

The patches are against commit `3f9617c`, from which `try` takes the sources: they do not follow later changes of `rtl/`.

```sh
N2D_RTL=$(rtl/design/try tlb64) target/release/n2d-chip --stats --lockstep build/rtl/hello.elf
N2D_RTL=$(rtl/design/try write-buffer) target/release/riscv-tests build/rtl/emu-diff-quick --latency 7 --max-cycles 600000

mkdir -p build/micro && rtl/design/micro.py build/micro
target/release/n2d-chip --stats --max-cycles 2000000 build/micro/walk64.bin

cargo build --release -p n2d-emu
gcc -std=c99 -O2 -o build/cpi-model rtl/design/cpi-model.c -ldl
build/cpi-model target/release/libn2d_emu.so build/demo/rom.bin build/demo/disk.img - 0 4697037
FRAMES=60 build/cpi-model target/release/libn2d_emu.so build/demo/rom.bin build/demo/disk.img - 0 12000000 \
    "doom -timedemo demo1 -stopat 700"
```

`build/demo` is made by `make image`; the numbers move a little with every new kernel. In the output, "buffer 4" is
`WBUF` = 4: three stores waiting and the one being accepted.
