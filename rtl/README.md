# The chip

The N2D machine of `docs/contracts/MACHINE.md` as a circuit, written in NHDL (`docs/hdl/LANGUAGE.md`).

```
machine.nhdl          Machine: core + memory macros + devices, address decoding, external event port
defs.nhdl             memory map, bundles (MemBus, RegPort); checked against contracts/n2d.def by chip-tb
core/core.nhdl        the hart: control FSM, translation, page-table walker, traps, retirement port
core/decode alu muldiv csr mmu
soc/                  clint plic uart sysregs (finisher, SYSINFO) blk fbctl audio input net fifo
tests/                bare-metal programs; tests/torture: random programs for lock-step comparison
```

## Core

Multi-cycle, one instruction at a time. The fetch of the next instruction overlaps the last cycle of the
current one, so ALU instructions, jumps and branches take 1 cycle, loads and stores 2, multiplications 2,
AMOs 4, divisions 18, CSR and mode changes 2. A TLB miss costs 5 more
(data) or 6 (fetch), 2 less for a superpage.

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

## Running things

```sh
tools/heavy timeout 900 make -C rtl check         # equivalence of every module, programs in lock-step
tools/heavy timeout 3000 make -C rtl test         # + riscv-tests, random programs
target/release/n2d-chip --help                    # run an image on the circuit (--gate: on the NAND netlist)
```

`--lockstep` compares every retired instruction and trap with `crates/emu` and stops at the first difference.
`--vcd FILE` dumps waveforms; `--trace FILE` writes the canonical trace.
