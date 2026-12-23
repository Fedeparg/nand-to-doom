# NHDL tools: command line and Rust API

The language is in [LANGUAGE.md](LANGUAGE.md). Everything here is the crate `crates/hdl` (`n2d-hdl`, library `n2d_hdl`, binary `nhdl`, std only).
Build with `tools/heavy timeout 300 cargo build --release -p n2d-hdl`; the binary is `target/release/nhdl`.

## Command line

```text
nhdl check FILE...              parse and elaborate every module whose parameters all have defaults (or just --top)
nhdl stats FILE... --top M      NAND, flip-flop and memory macro counts, logic depth
nhdl elab  FILE... --top M      write the flat netlist                       [-o FILE]
nhdl sim   FILE... --top M      simulate   [--engine fast|interpreter|gate] [--script S] [--cycles N] [--vcd F] [--dump PREFIX]...
nhdl equiv FILE... --top M      compare both simulators   [--cycles N] [--lanes 1..64] [--seed N] [--script S] [--no-scramble]
nhdl bench FILE... --top M      speed of both simulators  [--cycles N] [--script S, run first]
```

- `import` pulls in other files, so usually one file is enough. `--top` may be left out if there is only one module. `-P NAME=INTEGER` sets a `nat` parameter of the top module.
- The exit code is 0 only if everything succeeded; a failed `expect`, a violated `assert` or a mismatch counts as failure.
- `sim` without `--script` applies one reset cycle and runs `--cycles`; inputs stay 0. It ends by printing all outputs.
- `--dump core.alu` limits the VCD to names with that prefix (repeatable). Dumping everything is slow on a big design.

### Scripts

One command per line, `#` starts a comment, values are decimal, `0x...` or `0b...`:

```text
reset [n]                 hold rst for n cycles (default 1), then release it
poke NAME VALUE           set an input, register or memory word (`core.rf[5]`)
step [n]                  n clock edges (default 1)
expect NAME VALUE         fail unless equal
print NAME                show a value
load MEMORY FILE          fill a memory from a hex file, path relative to the script
until NAME VALUE LIMIT    step until equal; fail after LIMIT cycles
```

`rtl/examples/acc16_cluster.sim` is an example. With `equiv`, the script runs on both simulators in lock step, outputs compared in every cycle.

## Equivalence checking

`nhdl equiv` (or `n2d_hdl::equiv::equiv`) runs several independent random stimuli at once: the lanes of one bit-parallel gate simulation, each paired
with its own fast simulation. In every cycle it compares all outputs, all register bits and all memory words written; every 16 cycles all named signals; at the end all memory contents.
Random inputs favour corner values, some lanes hold inputs for a few cycles, `rst` is pulsed now and then.
Odd lanes also start from random register and memory contents, which reaches states that random inputs alone would not (`--no-scramble` disables this).

Both simulators run the *same elaborated design*. `equiv` therefore proves the lowering and the simulators, not that the design does what you meant:
that needs a testbench with a reference model.

## Rust API

```rust
use n2d_hdl::{compile_files, FastSim, GateSim, Sim};
use std::{path::PathBuf, sync::Arc};

let c = compile_files(&[PathBuf::from("rtl/chip.nhdl")], "Chip", &[])?;   // Err is a rendered message
eprint!("{}", c.warnings);
let design = Arc::new(c.design);                 // Send + Sync, shared by any number of simulators
let mut sim = FastSim::new(design.clone());      // or GateSim::new; both implement `Sim`

sim.mem_load("ram.words", 0, &kernel_image);     // little-endian bytes at a byte offset
sim.reset(1);
let (valid, data) = (sim.handle("uart_valid"), sim.handle("uart_data"));
for _ in 0..1_000_000 {
    if sim.get(valid) != 0 { host_uart(sim.get(data) as u8); }
    sim.step();
}
assert!(sim.failures().is_empty(), "{:?}", sim.failures());
```

| Method of `Sim` | |
|---|---|
| `peek(name)`, `peek_bits(name)` | any signal, part of a signal, or memory word, settled for the current inputs and state |
| `poke(name, v)`, `poke_bits(name, &v)` | inputs, registers, memory words, or parts of them; combinational signals cannot be poked |
| `handle(name)`, `get(h)`, `set(h, v)` | the same without the name lookup; use these in per-cycle loops |
| `step()`, `run(n)`, `reset(n)`, `cycle()` | clock edges |
| `mem_read`, `mem_write` (word), `mem_load`, `mem_dump` (bytes) | memories; backing store is allocated by page when first written, so a 128 MiB RAM costs only what is used |
| `failures()` | violated `assert`s as (cycle, message), at most 100 |

- Order within a cycle: set inputs, read outputs, `step()`. Outputs that depend combinationally on inputs may be read and answered in the same cycle.
- Unknown names, values that do not fit and other misuse **panic** with an explanation: they are testbench bugs.
- `Vcd::new(writer, &design, &prefixes)`, then `sample(&mut sim)` once before each `step()`, then `finish()`.
- `equiv_with(&design, options, |cycle, lane, pokes| ...)` adds directed stimulus on top of the random one.
- `gates::lower(&design)` gives the netlist; `GateSim::with_lanes(design, n)` simulates up to 64 stimuli at once.
- Elaboration recurses with the nesting depth of expressions and instances. For a big design call it from a thread with a large stack, as `nhdl` does.

## How it works

1. **Front end** (`lexer`, `parser`, `elab*`): symbolic execution of modules and blocks builds one hash-consed graph of word-level operations (`ir`).
2. **`resolve`**: undriven and loop checks; the result is a flat `Design`: a graph, registers, memories, named signals.
3. **`gates`**: lowers each operation to 2-input NANDs (ripple-carry adders, logarithmic shifters, column-compressed multipliers). Registers become D flip-flops;
   `rst` is ordinary logic in front of them. Memories of 4096 bits or more stay macros. No other primitive exists.
4. **`gatesim`** evaluates every NAND of that netlist in dependency order, once per cycle, on 64 independent stimuli per machine word.
5. **`fast`** splits values into 64-bit pieces, turns `match` chains into tables and compiles the graph to 16-byte instructions, grouped in small blocks.
   A block runs only when one of its inputs changed. Idle logic costs nothing, so speed depends on activity, not on size.
   On x86-64 Linux, `jit` translates the blocks to machine code; elsewhere (or with `FastSim::interpreted`) they are interpreted, about three times slower.
   The test suite runs both.

`Acc16Cluster` (seven busy 16-bit computers, 50,027 gates, 973 flip-flops, no idle logic) on a Ryzen 5 5600X: about 930 kHz with machine code, 300 kHz interpreted,
18 kHz on the gate simulator. Reproduce with `nhdl bench rtl/examples/acc16_cluster.nhdl --top Acc16Cluster --script rtl/examples/acc16_cluster.sim`.
