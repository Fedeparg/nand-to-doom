# Review of the HDL and its simulators (`crates/hdl`)

Independent, adversarial. The question: is the circuit faithful? That needs (a) a correct elaboration to gates,
(b) `fast` ≡ `gate`, (c) an `equiv` that cannot say "equal" when it is not.

**Result.** No wrong gate, no wrong value and no difference between the simulators was found, in the examples, the chip or random
programs. What was wrong is the evidence: `equiv` was random testing that the documentation called a proof, and it misses
real single-gate faults of the chip. It now proves equality, and the whole chip passes.
**The chip's behaviour and gate count did not change**: the text of its netlist (`nhdl elab`, 117,652 lines) is identical before and after, and `make -C rtl check` passes.

## Findings

| # | Severity | What | Status |
|---|---|---|---|
| 1 | high (claim) | `equiv` was random simulation; `TOOLS.md` said it "proves the lowering" | fixed: it proves it now |
| 2 | medium | `equiv --cycles 0` compared nothing and said ok | fixed |
| 3 | medium | `equiv` never compared assertions | fixed |
| 4 | low | `equiv` did not say how much of the circuit its stimulus reached | fixed |
| 5 | low | Two scopes that declare the same name gave two signals or macros of one name | fixed |
| 6 | low (doc) | Effect of a part write that is partly out of range was not specified | documented |
| 7 | low (doc) | `i == 4` on compile-time integers is not a `bit` everywhere | documented |
| 8 | note | Both simulators share the front end and the word-level simplifications | tested, not proven |
| 9 | note | Power-up state is all zeros in both simulators | see below |

1. **`equiv` is not a proof.** One gate of a chip module was changed at random, 58 times (Alu, MulDiv, CsrFile, Tlb, Cache, Uart, Net, Core).
   56 of the changes are real faults. With the setting of `make -C rtl check` (2000 cycles x 8 stimuli) random simulation **missed 10 of
   the 56**: 3 of 8 in CsrFile, 2 of 8 in Cache, 2 of 7 in Uart, 2 of 7 in Net, 1 of 2 in Core.
   Now `nhdl equiv` proves, for every state and input, that the NAND netlist and the program of the fast simulator compute the same next registers,
   memory writes, outputs, named signals and assertions (`src/prove.rs`, with its own graph `aig.rs` and SAT solver `sat.rs`). If it cannot, it says
   `UNKNOWN` and fails. All 24 entries of `MODULES` in `rtl/Makefile` are proven without an unknown bit; `Machine` has 16,084 bits and takes
   12 s and 53 MB. All 56 faults are refuted, each with a state and input on which the two simulators really differ.
   "Real" means: the simulators differ after one cycle from some state, which need not be reachable from reset.
   Tests: `tests/prove.rs`; the table: `N2D_DAMAGE=8 cargo test --release -p n2d-hdl --test prove -- --ignored --nocapture` (2 minutes).
2. **`--cycles 0`** is refused, in the library too; `--no-sim` asks for the proof alone. Test: `comparing_nothing_is_not_a_success`.
3. **Assertions**: a netlist whose assertion never fires was accepted. Now compared like named signals, and proven.
   Test: `a_wrong_assertion_is_noticed`.
4. **Coverage**: the report counts the gates that were seen at both 0 and 1. On `Machine`, 2000 cycles x 8 stimuli reach 74,243 of 110,165. Test: `unexercised_gates_are_counted`.
5. **Equal names.** Two generate loops with a `reg r` gave two signals `r[0]`; scripts, waveforms and `peek` silently used the first. With two
   macros, the text of `nhdl elab` was ambiguous: ports of both had the same name. Now the second is `r[0]'2`. No simulated value was wrong.
   Test: `equal_names_in_different_scopes_stay_apart`.
6. `x[base +: W] <- v` partly out of range writes the bits that are inside. `LANGUAGE.md` now says so.
7. The operator table says that `==` gives a `bit`. On two `nat` values it gives a compile-time condition, which is refused as an index or shift operand
   (`x[i == 4]`, `!(P == 8) >> n`). A clear error, never a wrong value. `LANGUAGE.md` now says so. Found by the random programs.
8. **What `equiv` cannot see.** Both simulators run the same elaborated graph, after its simplifications, so an error there is on both
   sides. Shown with four bugs planted in a copy (three wrong rewrites in `ir.rs`, one wrong operator precedence): `equiv` on `Core` accepts all four,
   and rightly so by its own definition. The defence is testing against evaluators that share no code with the compiler: `tests/fuzz.rs`
   (existed; finds three of the four) and the new `tests/fuzz_programs.rs` (finds all four). In the real compiler they found no error.
9. **Power-up.** Everything starts at 0; real flip-flops and RAM would not. By reading only: every register of `rtl/core` and `rtl/soc` that is state has a reset value; `rdata`
   registers are not reset but are read only after a request. Of the memories, the register file is cleared by the `Init` state, the TLB, cache data and tags are
   guarded by reset `valid` bits, and queues by their counters. RAM and the block and network buffers are visible to software before it writes them, and read 0.

## "Built from NAND": what the count means

`tests/netlist.rs` reads the text that `nhdl elab` writes with a separate evaluator of about 100 lines that knows `nand`, `dff`, macro `read` and macro
`write`, and nothing else. For seven examples it behaves like both simulators, and `nhdl stats` equals the number of `nand` and `dff` lines. An unknown primitive
would be an error. The text of `Machine` has 110,165 `nand` and 7,412 `dff` lines, the numbers of `stats`, and besides them only `input`, `output`, 11 `read` and 18 `write`. So the count comes from the netlist, and macros are the only thing that is not a NAND or a flip-flop.

Not counted: gates that only make named signals observable (probes) and assertions; `stats` counts circuit gates only.
A macro (a memory of 4096 bits or more) stands for: its bit cells, address decoders and read multiplexers; any number of asynchronous read
ports; any number of write ports in a fixed order, each with separately enabled parts; the range check of addresses; and its power-up contents. None of that is in the gate count.

## How the proof was attacked

- **Truth by enumeration.** Five small designs (arithmetic, shifts, products, registers with an assertion, a memory with two write ports), 750 netlists with one
  damaged gate. Each verdict was compared with the result of trying every state and input: 674 harmful ones all refuted, 76 harmless ones all accepted.
- **Everything but gates**: 273 netlists with a wrong flip-flop input, power-up value, macro address, enable or data, or assertion: none accepted that simulation can tell apart; 205 refuted, 68 unknown. (A net that
  is read before it is computed is always unknown; the 68 were not sorted by cause.)
- **No effort allowed** (0 conflicts): 62 of 200 become unknown, none wrongly equal.
- **Meaning of tape instructions**: each of the 26 kinds without memory on 600 random operands against the interpreter; macro reads and writes beyond the end on all engines (`macro_addresses_beyond_the_end`).
- **Skipped blocks**: the fast simulator does not run a block whose inputs did not change. The proof checks that everything a block reads is announced to it.
- **Machine code** is outside the proof. `nhdl equiv` runs every block on 200 random inputs and compares results and wake flags with the interpreter.

Trusted without proof: `aig.rs`, `sat.rs`, `prove.rs`, and that the main loops of both simulators clock registers, write memories and handle wake flags as `prove.rs` assumes.
Simulation in lock-step tests those.

## Random programs against an oracle

`tests/fuzz_programs.rs` writes random source programs and runs them on the netlist, the machine code, the interpreter and a naive interpreter of `LANGUAGE.md` that keeps
every value as a list of bits. It covers what `fuzz.rs` does not: nested expressions with as few parentheses as the precedence table allows, context-given widths,
`logic` blocks with `if`, `match`, `for`, `let` and `var`, run-time indices on both sides of an assignment, structs, arrays, enums, functions, partial memory writes,
parameterised instances, items in any order. Names, outputs, registers and memories are compared, `equiv` runs on every program, and the proof on a sample.
Result: 6,000 single modules and 2,000 four-module hierarchies, none rejected, no difference. Of 180 programs given to the proof, 173 were proven completely and none refuted; on the 7
others the solver gave up on some bits (0.4 % of all; not looked into further).
More: `N2D_FUZZ_SEEDS=FIRST..LAST cargo test --release -p n2d-hdl --test fuzz_programs single_modules`.
The first versions of the generator produced invalid programs; the rejections looked at were the generator's mistakes, except finding 7.

`tests/exhaustive.rs`: 24 operators and combinations on all pairs of values of 1 to 4 bits. No difference.

## Read, no error found

Gate lowering, `narrow`, `tabulate`, scheduler, `match` cubes, driver and loop checks, JIT encodings, calls and W^X mapping. Tape indices are validated once
(`Tape::validate`); indexed selects and memory addresses are checked at run time by value in the interpreter and the machine code. No nondeterminism was found.

## Not reviewed

- `bench`, the VCD writer beyond its existing test, quality of error messages, the JIT on anything but x86-64 Linux.
- Whether the chip does what RISC-V says: that is `rtl/`'s lock-step with the emulator.
- The proof covers each module with the parameters given to `equiv`; `Machine` with its defaults. Other RAM sizes or latencies are other designs.
- A machine-checked link from the source to the netlist: elaboration rests on testing (finding 8).
