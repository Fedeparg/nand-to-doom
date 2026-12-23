# Review of the HDL and its simulators (`crates/hdl`) — WORK IN PROGRESS

State: the source was read completely; **nothing has been built, run or fixed yet**. Everything below comes
from reading and still needs a failing test.

## Candidate findings (unconfirmed)

1. `equiv` is random simulation, not a proof, but `docs/hdl/TOOLS.md` says it "proves the lowering" and the CLI prints "ok".
   Plan: say "no mismatch found", and report the gates that never toggled in any lane as unexercised.
2. `equiv --cycles 0` compares nothing during simulation and still reports ok. Plan: refuse it.
3. `equiv` never compares assertions: a wrong `any_fail` in `fast` would go unnoticed. Plan: compare them per lane.
4. Both simulators start from the same simplified word-level graph (`Graph::*` in `ir.rs`), so a wrong rewrite there is
   invisible to `equiv`, for the chip too. Plan: source-level fuzz with its own oracle; maybe an elaboration mode
   without the algebraic rewrites, compared with the normal one on the chip's modules.
5. Stimulus is weak for comparisons with wide constants (`x == 0xdeadbeef`). Plan: take values from the design's constants
   and from other signals.
6. Power-up state is all zeros on both simulators, so a design can silently depend on it (registers without a reset value,
   memories). Plan: list those of `rtl/`, and randomise them before reset.
7. Two generate loops that declare the same name give two signals called `a[0]`; the name table keeps the first silently.
8. A part write `x[base +: W] <- v` that is partly out of range writes the bits that fit; LANGUAGE.md does not say so.

## Read and found no error (by reading only)

Gate lowering (adders, comparators, shifters, Baugh-Wooley products, decoders, selects, reset, small memories), `narrow`,
`tabulate`, the tape scheduler and wake lists, JIT encodings, call alignment and W^X mapping, `match` cube algebra,
statement merging, driver and loop checks. Counts come from the netlist (`gates.len()` minus probe gates); all
flip-flops are counted. Primitives are NAND, DFF and macros (memories of 4096 bits or more).
What a macro abstracts: any number of asynchronous read ports, any number of write ports in textual order with separately
enabled parts, range checks, and power-up contents.

## Gaps in the existing tests

`tests/fuzz.rs` has an independent evaluator, but one operator per `let`: no nested expressions or precedence, no
`logic` blocks with nested `if`/`match`/`for`/`var`, no variable-index writes, structs, arrays, instances or partial memory writes.

## Remaining steps

1. Baseline: `tools/heavy timeout 600 cargo test --release -p n2d-hdl`.
2. New fuzz covering the gaps above, against gate, JIT and interpreter; every operator exhaustively at widths 1 to 4.
3. Mutation test: let `equiv` take a prepared `GateSim` (its `net` is public), change single gates, study the survivors.
4. Evaluate the text of `nhdl elab` with a separate small netlist evaluator; compare values and counts with `stats`.
5. Confirm 1 to 8: failing test first, one commit per fix. Then `tools/heavy timeout 900 make -C rtl check`.
6. Finish this document.
