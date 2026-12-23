# Review of the emulator (`crates/emu`, `crates/cosim`)

Independent, adversarial. Judges: the text of the RISC-V specifications, and QEMU 10.0.13 through
`tests/emu-diff/run`. The chip was not used as a judge: it agrees with the emulator by construction.

## Findings

| # | Severity | What | Status |
|---|---|---|---|
| 1 | high (spec) | A page-table *pointer* with D, A or U set was followed | fixed; **the chip needs the same change** |
| 2 | medium (host) | A guest that provokes replies and never receives fills the host's memory | fixed |
| 3 | medium (host) | SYN + RST in a loop leaves one host thread per connection, for up to 20 s each | fixed |
| 4 | medium (trace) | The trace could show an instruction that is not the one that ran | fixed |
| 5 | low (host) | C ABI: null pointers crash; `n2d_alloc` aborts the module when memory runs out | fixed |
| 6 | medium (policy) | `--net` opens every port of the host's 127.0.0.1 to the guest | open, see below |
| 7 | low | `n2d-tracediff` calls two empty traces "identical" and exits 0 | open |

1. **Reserved bits in non-leaf PTEs** (`mmu.rs`, `translate`). Privileged spec 4.3.1: "For non-leaf PTEs,
   the D, A, and U bits are reserved for future standard use"; 4.3.2 step 3: reserved bits set → page
   fault. The walk ignored them. QEMU faults: with the fix removed, 21 of the first 40 random programs
   differ from QEMU; with it, none. Test: `reserved_bits_in_a_page_table_pointer_fault`. The chip had
   (and has) the same hole. In `rtl/core/core.nhdl`, `pte_ok`, the non-leaf arm has to become
   `!walk_leaf_level && (pte & 0xd0) == 0`. In lock-step with the
   fixed emulator on random programs 1–25, the chip as merged differs in 14; with that line changed (in
   a scratch copy, `N2D_RTL`), in none.
2. **Unbounded reply queue** (`net/mod.rs`, `Link::frame`). Every guest frame can cause a reply; those that
   do not fit in the 64-frame device queue waited in a list without limit: 20 000 pings held 28 MB. A
   guest needs a handful of instructions per ping. Now at most 1024 frames wait and the rest are lost, as
   on a real link; TCP retransmits. Test: `a_guest_that_never_receives_does_not_fill_the_host`.
3. **Threads of abandoned connections** (`net/host.rs`). `MAX_FLOWS` counts connections, but a RST removes
   the connection while its thread stays in `connect_timeout`; a machine reset forgot the running name
   lookups too. 600 connections left 600 threads. Now at most 64 connecting and 16 resolving threads
   exist, resets included; beyond that a connection is refused and a query is ignored.
   Test: `abandoned_connections_do_not_pile_up_threads`.
4. **Trace after a PTE change without `sfence.vma`** (`mmu.rs`, `peek_insn`). The instruction ran from the
   TLB, as the spec allows, but the record was made by walking the tables again: it showed `00000000`
   and no register. Now both use the TLB. Test: `trace_shows_the_instruction_that_ran`.
5. **C ABI**. Null with a non-zero length was dereferenced (SIGSEGV natively; in WebAssembly address 0 is
   valid memory, so it would be read or overwritten silently). `n2d_disk_attach(0, 0)`, the natural "no
   disk", built a `Box` from null (undefined behaviour); it now detaches the disk. `n2d_alloc` returns
   null when there is no memory. Test: `whole_surface`. A non-null pointer that does not come from
   `n2d_alloc` cannot be checked; that stays the host's duty.
6. **`--net` and the host's loopback.** Port P of 10.0.2.2 is port P of 127.0.0.1, TCP and UDP, for every P.
   Services listening there usually trust whoever can connect (databases, development servers, Docker or
   browser debugging ports). `routable` also lets the guest reach the host's LAN and 169.254.169.254.
   Suggested default: `--net` gives the built-in services and the Internet; the loopback needs
   `--net-host PORT[,PORT...]`, an allow-list checked in `Host::connect` and `Host::send_udp` (refuse as a
   closed port); private and link-local ranges behind `--net-lan`. Not done here because it changes the
   documented interface and `tests/kernel/net.py --host`, which would have to name its two ports. WebAssembly
   and `--deterministic` have no host network and are not affected.
7. A harness that forgets to produce traces passes. Exit 2 when both traces are empty would be safer.

## Compared with QEMU

`tests/emu-diff/run [SEED [COUNT]]` runs directed and random programs on both and compares the UART output
byte by byte: every trap (cause, epc, tval, status, pending interrupts, checksum of the registers) and the
data memory. The random programs run in M, S and U with random delegation, `mstatus` (MPRV, SUM, MXR, TVM,
TW, TSR), counter enables, STCE and software-set interrupts. They contain valid and invalid instructions,
accesses to all implemented CSRs and some others, xRET, atomics, loads, stores and jumps through damaged
page tables, and PTE edits followed by `sfence.vma` with and without an address. `directed/code.S` has
self-modifying code (all store kinds, through an alias), `satp` switches, remapped code and execution that
runs from one page into the next.

Result with the fixes: `run 1 400` gives 401 equal, 0 different.

Differences where QEMU is the one that departs from the spec, or the spec leaves a choice; the generator
avoids them: several interrupts pending for one mode are taken in numerical order; writing `stimecmp` with
STCE = 0 clears the software STIP; an SC without a reservation does not translate its address (contract §8
does); an AMO reads before it checks for write permission, so an unmapped physical page wins over the page
fault; `wfi` trapping in the last word of a page reports `mepc` + 0x1000.

## Checked and found sound

- By test: interrupt order, delegation and enables for all six sources at once
  (`interrupts_are_taken_in_the_order_of_the_spec`). A kernel boot with a shell session, timed UART and
  input events and the network gateway gives the same trace, registers and output when cut into random slices
  of up to 3, 1000 and 100 000 ticks, traced or not (`tests/slicing.rs`, 1.35 M records). 200 000 damaged
  DNS, DHCP, TCP and IP packets with valid checksums do not make the gateway panic or exceed its limits
  (`malformed_packets_do_no_harm`).
- By reading, against the specs and MACHINE.md: CSR legality and WARL masks; counter writes; the time model,
  `next_event` and `wake_time` for every source; coherence of the decoded-code cache and the TLBs (stores,
  AMO, SC, aliases, host loads, cache overflow); every device register of §4, bus widths and unmapped
  holes; the bounds of ELF loading and of `n2d_mem_read`/`n2d_load_*`; TCP sequence and window arithmetic.
- Not reviewed in depth: user mode (`user.rs`), terminal handling of the CLI.

## Contract ambiguities

- §8 "A trap consumes one unit of a host run budget": true of exceptions; taking an *interrupt* is free. It
  cannot hang the host and the guest cannot see it. Say "exception", or ignore it.
- Translations that are changed without `sfence.vma`: the emulator keeps 1024 data and 256 fetch entries, the
  chip 16 and 16, so a program that omits the fence can give different traces with both being correct. §8
  should say that lock-step only holds for programs that fence.
- `mip.STIP` when STCE goes 1 → 0: the emulator (and the chip) bring back the software bit as it was before.
  The spec does not define it.
- §4 NET "Host RX queue: 64 frames": the frame in the RX buffer is not counted, so 65 fit.

## Speed

`cargo run --release -p n2d-emu --example mips`, before → after (same loops, shared machine):
alu 256 → 245, copy 472 → 475, cross-page calls 464 → 460 MIPS. No change in the interpreter loop.
