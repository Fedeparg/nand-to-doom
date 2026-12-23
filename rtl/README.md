# The chip

The N2D machine of `docs/contracts/MACHINE.md` as a circuit, written in NHDL (`docs/hdl/LANGUAGE.md`).

```
machine.nhdl          Machine: core + memory macros + devices, address decoding, external event port
defs.nhdl             memory map, bundles (MemBus, RegPort); checked against contracts/n2d.def by chip-tb
core/core.nhdl        the hart: control FSM, translation, page-table walker, traps, retirement port
core/decode alu muldiv csr mmu
soc/                  memory (RAM, ROM, caches) clint plic uart sysregs (finisher, SYSINFO) blk fbctl audio input net fifo
tests/                bare-metal programs; tests/torture: random programs for lock-step comparison;
                      tests/long: kernel suite and Doom, in several bounded runs
design/               prototypes and the cycle model behind docs/design/chip-write-buffer.md; not part of the chip
```

## Core

Multi-cycle, one instruction at a time. The fetch of the next instruction overlaps the last cycle of the
current one, so ALU instructions, jumps and branches take 1 cycle, loads and stores 2, multiplications,
LR and CSR accesses 2, AMOs 4, divisions 18 (measured with 200 copies of each in a row). A TLB miss adds the
page-table walk: by the state machine 5 cycles for data and 6 for a fetch, 2 less for a superpage.

Why this shape: MACHINE.md §2 makes time a function of retired instructions, so interrupts must be sampled
exactly between instructions. With one instruction in flight that is a single condition (`boundary` in
`core.nhdl`) and everything commits in the one cycle where `retire` = 1.

- **Bus.** One outstanding request; `ready` = the last one has completed and its data is on `rdata`. Requests
  are checked against the physical memory attributes (`pma`) before they are made, so the bus has no error
  response and device side effects never belong to an instruction that traps.
- **TLB.** 32 entries, direct mapped, half for fetches and half for data. Permissions are checked on every
  lookup; an access the TLB would refuse is walked again, so a fault always reflects the tables in memory.
- **Devices** answer in one cycle, except BLK commands, NET transmission and frame hand-over, which hold
  `ready` low. No instruction retires meanwhile, so no time passes.
- **External events** enter through one port with their `mtime` stamp. The circuit itself holds the next
  instruction until every event that is due has been delivered.

The critical path is long (instruction word → registers → ALU → next pc → TLB → RAM address, in one cycle).
That is a choice for a simulated machine; a physical one would need a pipeline.

## Parameters of `Machine`

| | |
|---|---|
| `RAM_SIZE`, `TIMEBASE_HZ` | what SYSINFO reports and the time model uses |
| `RAM_LATENCY` (0) | above 0, RAM needs that many cycles per write and `RAM_LATENCY` + 8 per 8-word line, and an instruction and a data cache (direct mapped, write-through) hide part of it. Only cycle counts change: time counts instructions, so programs cannot tell |
| `CACHE_LINES` (128) | lines of 32 bytes in each cache |
| `TRACE` (1) | the retirement port. It is registered: a record appears one cycle after the instruction. 0 leaves it out (ports tied to zero); no measurable effect on simulation speed |

There is no write buffer: every store waits for a slow RAM, which dominates the CPI when `RAM_LATENCY` > 0.

## Running things

```sh
tools/heavy timeout 900 make -C rtl check         # equivalence of every module, programs in lock-step
tools/heavy timeout 3000 make -C rtl test         # + riscv-tests, random programs
tools/heavy timeout 600 make -C rtl emu-diff SEEDS=100   # the programs also compared with QEMU, on the chip
tools/heavy timeout 600 make -C rtl torture SEEDS=100    # our own: damaged page tables, external interrupts
tools/heavy timeout 900 rtl/tests/long kernel 800  # the full kernel suite in lock-step; repeat until it ends
target/release/n2d-chip --help                    # run an image on the circuit (--gate: on the NAND netlist)
```

`nhdl equiv` only shows that the two simulators agree on a module. What says that a module is *right* is
`crates/chip-tb/tests/modules.rs` (MulDiv, Queue, PLIC against models) and the lock-step runs of the whole machine.

`--lockstep` compares every retired instruction and trap with `crates/emu` and stops at the first difference.
`--vcd FILE` dumps waveforms; `--trace FILE` writes the canonical trace.
`--save` and `--resume` cut a long run into bounded ones: the checkpoint holds every register and memory word of
the circuit, and the emulator runs again, untraced, to the same instruction. `--equiv` runs both simulators side by
side from reset or from a checkpoint and compares all registers in every cycle. `--activity N` lists the signals by
how often they change.

### What the random programs cover

`tests/torture` changes PTEs all the time, at both levels: reserved bits in pointers, pointers at the last level,
W without R, misaligned superpages, tables and pages outside memory or beyond 4 GiB, devices. Each edit is fenced
in one of the ways the specification allows, because the size of a TLB is not specified: without a fence the
emulator (1024 + 256 entries) and the chip (16 + 16) may both be right and differ. An event script raises UART, INPUT
and NET interrupts at random times; vblank and audio come from the timebase, set to 1 MHz so that they happen. Priorities,
thresholds, enables, `mideleg` and the M and S timers change at random. `--tally` prints how often each trap
was compared and each PLIC source claimed: look at it after changing the generator.

## Speed

The `fast` simulator only evaluates what changes, so units that few instructions use (device bus, CSR file, multiplier,
AMO unit, page-table walker) are fed zeros when idle, and what follows from `mtime` is not counted a second time:
`mcycle` and `minstret` are kept as distances from it, vblank and audio as the time of the next pulse.
