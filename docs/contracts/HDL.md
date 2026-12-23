# Contract: hardware description language and simulators (v1 requirements)

The language itself is designed by the HDL team; its reference lives in `docs/hdl/LANGUAGE.md` and is the
contract between the HDL team and the chip team. These are the requirements it must meet.

- **Own language** ("NHDL", files `*.nhdl`), own parser/elaborator/simulators in Rust (`crates/hdl`), std-only where reasonable.
  Not Verilog, not VHDL, not a Rust-embedded DSL.
- Synchronous RTL: modules with typed ports, fixed-width bit vectors, combinational expressions and blocks, registers with
  explicit clock/reset semantics (single clock domain is enough), instances, parameters/generics, constants, enums or named
  encodings, `if`/`match`, memories (RAM/ROM arrays with sync write and sync or async read), and a way to mark a port bundle.
- Static checks: width mismatches, multiple drivers, combinational loops, undriven signals, incomplete assignment (no inferred latches).
- **Elaboration to gates**: every design lowers to a flat netlist of 2-input NAND + D flip-flops (+ memory macros for arrays above a
  size threshold, and nothing else). Gate and flip-flop counts are reported.
- **Two simulators, one judge**:
  1. `gate` — the reference: simulates the NAND/DFF netlist itself, faithfully (bit-parallel/levelised is fine, but it evaluates the actual gates).
  2. `fast` — word-level, compiled/levelised from the RTL, as fast as possible (the chip must run the kernel boot; aim ≥ 200 kHz on the CPU).
  They are checked against each other by `nhdl equiv`: a proof (own SAT solver) that the netlist and the fast simulator's program agree for every state and input, plus stimulus; UNKNOWN is a failure — every chip module and the top level. The proof does not cover the front end and IR rewrites shared by both simulators (covered by a differential fuzzer against an independent interpreter).
- Testbench interface from Rust: poke inputs, step the clock, peek any signal by hierarchical name, preload/inspect memories,
  VCD waveform dump. CLI: `nhdl check|elab|sim|equiv|stats`.
- External devices of the machine (disk contents, host UART, frame capture, event script) are modelled in the Rust testbench
  (`crates/cosim`), attached to ports of the top-level chip module.
- The chip (`rtl/`) is written only in NHDL. RAM is a memory macro; caches, MMU/TLB, CSRs, interrupt logic, timers, PLIC, UART and the
  N2D device controllers are real logic.
