# The chip

The N2D machine of `docs/contracts/MACHINE.md` as a circuit, written in NHDL (`docs/hdl/LANGUAGE.md`).

```
machine.nhdl          Machine: core + memory macros + devices, address decoding, external event port
defs.nhdl             memory map, bundles (MemBus, RegPort); checked against contracts/n2d.def by chip-tb
core/core.nhdl        the hart: control FSM, translation, page-table walker, traps, retirement port
core/decode alu muldiv csr mmu
soc/                  memory (RAM, ROM, caches) clint plic uart sysregs (finisher, SYSINFO) blk fbctl audio input net fifo
tests/                bare-metal programs; tests/torture: random programs for lock-step comparison;
                      tests/long: kernel suite and Doom, in several bounded runs; tests/seeded.py: do the checks notice?
capture/              the animations of docs/img: the circuit drawing Doom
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
- **TLB.** 128 entries, direct mapped, half for fetches and half for data (`TLB_BITS` in `core/mmu.nhdl`). Permissions
  are checked on every lookup; an access the TLB would refuse is walked again, so a fault always reflects the tables
  in memory.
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

With `RAM_LATENCY` = 0 no store waits for RAM. Above 0 an idle RAM takes a store and the core goes on; a store waits only
while the RAM is still busy with an earlier one. With latency 10 that happens to about half of the stores in Doom, where
it costs about as much as the misses of either cache, and to four in five while the kernel boots, where it costs more
than all the rest of the slow RAM together. There is no deeper write buffer: `docs/design/chip-write-buffer.md` designs
one, and says what helps more. Only tests use a slow RAM.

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
`crates/chip-tb/tests/modules.rs` (MulDiv, TLB, Queue, PLIC against models) and the lock-step runs of the whole machine.

`--lockstep` compares every retired instruction and trap with `crates/emu` and stops at the first difference. The trace
has a store as the core asked for it, with its virtual address, so at the end of the run, and before a checkpoint, all
of RAM and the framebuffer are compared too. A failed `assert` in the NHDL (there are two, about the bus protocol) ends
`n2d-chip` with status 4. `make -C rtl seeded` puts known bugs into copies of the chip and checks that the run meant to
catch each one does.

`--stats` prints cycles, instructions and CPI. While the core sleeps in WFI every tick of `mtime` is a clock cycle in
which nothing retires; these are counted apart and are not in the CPI. (Until December 2026 they were, so older CPIs of
runs that sleep are too high.) The kHz include them, and they are cheap: to compare speeds, use instructions per second.
`--max-time N` stops at that `mtime`, which does not depend on the design: with it two designs run the same stretch.
`--vcd FILE` dumps waveforms; `--trace FILE` writes the canonical trace.
`--save` and `--resume` cut a long run into bounded ones: the checkpoint holds every register and memory word of
the circuit, and the emulator runs again, untraced, to the same instruction. `--equiv` runs both simulators side by
side from reset or from a checkpoint and compares all registers in every cycle. `--activity N` lists the signals by
how often they change.

### Pictures of the circuit at work

```sh
tools/heavy timeout 1200 make -C rtl tools        # once, then the programs: seconds
make -C kernel all && make -C fs all && make -C ports/doom target && make -C desktop fonts
tools/heavy timeout 1450 rtl/capture/doom 1200    # repeat while it exits with 124; about 20 minutes in all
```

makes the three pictures `docs/img/doom-circuit*` again. Nothing in them is drawn by hand or interpolated: every one is
what a memory of the circuit held at the clock cycle in the caption, and the runs are in lock-step with the emulator.

- `doom-circuit.gates.gif`: the first frame of the first demo being drawn, on the **NAND netlist**, gate by gate
  (`--gate`). The circuit gets there on the `fast` simulator, and the netlist goes on from its checkpoint. Doom draws in a buffer of its
  own and copies the result to the framebuffer when it is complete, so these pictures are of that buffer, in the circuit's RAM,
  with the palette the game has there (`--indexed`). 4.1 M cycles, 2.8 M instructions, 8.3 minutes at 8.2 kHz.
- `doom-circuit.gif`: the **framebuffer**, on the `fast` simulator, from the title picture into the demo. The run takes 359 M
  cycles at 1.6 MHz; in 90 M of them the core sleeps in WFI, which is cheap to simulate. A picture may fall in the middle of a copy and show parts of two frames.
- `doom-circuit.png`: the last frame that run presented, equal to the emulator's.

`n2d-chip --capture FILE --every N` is the general tool: it takes a picture at every multiple of N cycles since reset, across
checkpoints. `n2d-frames` lists the frames a program presents and when, with the emulator.

### What the random programs cover

`tests/torture` changes PTEs all the time, at both levels: reserved bits in pointers, pointers at the last level,
W without R, misaligned superpages, tables and pages outside memory or beyond 4 GiB, devices. Each edit is fenced
in one of the ways the specification allows, because the size of a TLB is not specified: without a fence the
emulator (1024 + 256 entries) and the chip (64 + 64) may both be right and differ. The pages differ from one another in
single address bits, so that a TLB that leaves one out of its index or tag takes the wrong entry. An event script raises UART, INPUT
and NET interrupts at random times; vblank and audio come from the timebase, set to 1 MHz so that they happen. Priorities,
thresholds, enables, `mideleg` and the M and S timers change at random. `--tally` prints how often each trap
was compared and each PLIC source claimed: look at it after changing the generator.

## Speed

The `fast` simulator only evaluates what changes, so units that few instructions use (device bus, CSR file, multiplier,
AMO unit, page-table walker) are fed zeros when idle, and what follows from `mtime` is not counted a second time:
`mcycle` and `minstret` are kept as distances from it, vblank and audio as the time of the next pulse.
