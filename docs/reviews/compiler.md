# Compiler review (ncc1 + driver)

The reviewer did not write the code. Reviewed: `main` up to 7623b4e (includes the optimiser work that landed from
`worktree-agent-a537c816eb4c95750`). Everything below was run with the project's own assembler, linker and emulator
(`NCC_TOOLCHAIN=n2d N2D_EMU=.../n2d-emu`); the reference is RISC-V GCC under qemu (`tools/dk`) and, for generated
programs that do not depend on the data model, host GCC with ASan/UBSan.

## Findings

| # | Severity | Where | What | Levels | Test | Fix |
|---|---|---|---|---|---|---|
| 1 | high (silent miscompile) | `optmem.c` `mem_analyse` | Escape analysis made one reverse-postorder pass. A loop-header phi was examined before the address computed later in the body (`p = &a[i]`) had its slot recorded, so the slot counted as not escaping: stores through `p` were invisible to load forwarding (and to dead-store elimination and LICM, which use the same answer). | -O1, -O2 | `regress/rv-escape-phi.c` | a6981c0 |
| 2 | high (silent miscompile) | `optssa.c` `narrowed`, `irgen.c` `gen_param` | mem2reg marked *any* parameter stored into a `char`/`short` variable as already extended by the caller. Once the value pass had dropped the cast in front of the truncating store, `int v; signed char c = (signed char)v;` read `c` back as the whole `v`. | -O2 | `regress/rv-param-narrow.c` | bfc3880 |
| 3 | high (silent miscompile, wild loads) | `emit.c` `save_for_call` (with `post.c` `unreachable`) | The post-pass removes code nothing reaches any more *after* register allocation (the `default:` of a switch whose table covers every value of the selector). A call removed there kept its entries in the list of caller-saved registers to store/reload around calls; emission consumed that list in step with the calls it emitted, waited for the removed call forever, and **no later call in the function saved or reloaded anything**: every value kept in a caller-saved register across a later call was garbage. | -O1, -O2 | `regress/rv-switch-default.c` | 7c31a10 |
| 4 | high (silent miscompile) | `post.c` `tail_calls` | A call followed by the return became a tail call although a value was kept in a caller-saved register across it. `void h(void); int f(int x) { if (x < 0) { h(); return x; } return x + 1; }` keeps `x` in a0 with a store before and a reload after the call (cheaper than a callee-saved register on a path that is not always taken); the move into a0 for the return is then no code, the call looked like the last thing the function does, and `tail h` returned whatever `h` left in a0 (a0/a1 for `long long`, small structs, pointers alike). Any callee without arguments that is not inlined triggers it. Before fix 3 it also left every later call of the function without its saves. | -O1, -O2 | `regress/rv-tail-saved.c` | a3a7e3a |
| 5 | low (crash on hostile input) | front end, `irgen.c` | Recursive descent without a depth limit: input nested deeper than about 21 000 levels (parentheses, blocks, `?:`, casts, declarators, initialisers, struct bodies, … 22 kinds tried) overflowed the host stack (SIGSEGV, no diagnostic). | all | `run-errors` (`deep` cases) | 9468ba1: refused above 5000 levels with a message |
| 6 | low (compile time) | optimiser at -O2 | Deeply nested loops cost about O(depth³): 1000 nested `for` 2.9 s, 2000 nested 22.5 s on the host. 9900 nested `?:` or `&&` at -O2 on the 16 MiB target end with "out of memory" (clean message). | -O2 | — | not fixed (optimiser author) |
| 7 | low | `libc/rt` complex division | `ieee/cdivchk{d,f}` abort even with `libc/math` supplied: they want the extended-range complex division of libgcc, ours is the plain scaled formula (results lose accuracy or overflow near the ends of the exponent range). | all | c-torture exclusion | not fixed |
| 8 | info | `irgen.c` | `setjmp` is recognised by name only (a call through a pointer to it, or a wrapper, gets no protection for locals). | -O1, -O2 | — | not fixed; documented |

All regress tests were seen failing before their fix and their `.expect` comes from GCC (same output at -O0 and -O2).
Finding 4 was not found by a generator: it came from asking what else the list of saves around calls is not told about
(the question finding 3 raised), then a hand-written probe. The generator's functions all had an array on the stack,
which rules tail calls out; it now has functions without one.

Reach of each miscompile on the code we ship, measured by comparing the assembly before and after the fix:
- 1 and 2: ncc1's own sources, `libc/rt` and the regress suite are byte-identical at -O1 and -O2.
- 3 and 4: 1770 files (ncc1, `libc/rt`, c-torture), the 280 system sources (`kernel`, `libc`, `fs`, `net`, `user`,
  `desktop`, `rom`, `ports/doom`) and the 84 doomgeneric sources that preprocess stand-alone with approximate include
  paths (not the real build): **no file changes** at -O1 or -O2 with either fix. 3 needs a call inside a default that only becomes
  unreachable in the back end, and a value saved around a later call. 4 needs a function that returns one of its
  own values unchanged right after a call without arguments on a conditional path; nothing we ship has that shape
  today, but it is ordinary C.

## Method

### Differential generators (`cc/tests/gen/*.py`, driven by `cc/tests/run-gen`, compared by `cc/tests/run-diff`)
Every generated program prints a transcript. `run-gen --validate` first runs it on the host under
ASan/UBSan/float-cast-overflow (a program that is not clean is a generator bug, never a compiler failure) and keeps what
it printed; `run-diff` then compiles it at `-O0`, `-O1`, `-O2`, `-O2 -regs=2`, `-O1 -regs=3` and compares every
transcript with the host's. `--ref` adds RISC-V GCC. `make -C cc test` runs 60 seeds of each.

| Generator | Aims at | Programs run in the review | Found |
|---|---|---|---|
| `genmem.py` | escape/alias analysis: pointers through phis, into arrays and struct members, address-taken locals in loops, calls that write globals, narrow types through every promotion | 1100+ | finding 2 was confirmed with it; 9 of 100 programs fail on the pre-fix compiler |
| `genloop.py` | LICM and induction variables: 13 loop forms, counters s32/u32/s64/u8/s16, bounds at the ends of the type, counters that really wrap, `<=` against the maximum, do-while without guard, pointer loops, calls and hidden writers in the body | 900+ | — |
| `genconst.py` | folding against target arithmetic: each constant expression as static initialiser, as local, from `static const` leaves and from volatile leaves (must be equal), plus enum / array size / case label for integer constant expressions; long long, shifts, division edges, float/double conversions | 720 | — |
| `genflow.py` | back end: gotos, `&& \|\| ?:`, dense/sparse/negative/64-bit/narrow switches, recursion, function-pointer tables, structs by value, varargs, 13-argument calls, frames up to 12 KiB; small functions that end in a call or return right after one (added after finding 4) | 550 | finding 3 (2 of 140 programs); finding 4 once it had the small functions (16 of 60 programs fail on the compiler before the fix) |

**How strong are they?** Mutation test: 10 bugs seeded one at a time into a scratch copy of the optimiser, 100 genloop +
100 genmem programs, -O0 against -O2 (unmutated control: 0 / 0).

| Seeded bug | genloop | genmem |
|---|---|---|
| LICM ignores stores in the loop | 100 | 100 |
| LICM ignores calls in the loop | 5 | 0 |
| `ivs`: `<=` treated as `<` | 10 | 0 |
| `ivs`: no entry guard needed | 12 | 0 |
| `ivs`: step rounding | 3 | 0 |
| alias: two accesses to one object never overlap | 37 | 17 |
| alias: pointer never reaches a global | 9 | 5 |
| alias: overlap test one-sided | 0 | 3 |
| calls never write globals | 91 | 100 |
| pointer never reaches an escaped slot | 0 | 15 |

Every mutant is killed by at least one generator. No back-end mutants were tried.

### Reading
Read in full: `optmem.c`, `optval.c`, `optfold.c`, `optslot.c`, `optloop.c`, `optssa.c` (mem2reg half), `opt.c`,
`optcfg.c` (`thread_jump`, `skip_phis`, `skip_empty`, `join`), `post.c`, the call-save half of `regalloc.c` and `emit.c`,
and the whole diff of the optimiser branch that landed (pass gating by `opt_did`, lazy `need_defs`, `find_defs_room`,
the value table growth, `cond_branch` with `REACH 4000`, inlining limits): no further finding.
Found sound: range analysis and algebraic rewrites of the value pass, store/load forwarding across merges and loop
headers, folding against RV32M (division by zero, `INT_MIN / -1`, shifts, `mulh`), slot splitting and dead stores, LICM,
induction variables.

### Front-end robustness
- `run-errors --fuzz` (token and byte damage of valid programs) under a host build of ncc1 with ASan+UBSan, seeds 3, 7,
  11–13: about 2200 inputs, no crash, hang or sanitizer report besides finding 5. `run-errors` now counts a sanitizer
  report as a crash and has 22 kinds of 200 000-level nests (must be refused or compiled) and 11 nests at ten times the
  C99 translation limits (must compile).
- The sanitised compiler over its own sources, `libc/rt`, the regress suite and all of c-torture (1770 files, -O2,
  `-verify-ir`): no report.
- Deepest nesting in real code: 78 (c-torture), 36 in ncc1 itself. The limit of 5000 fits the kernel's 8 MiB user stack:
  an RV32 build with the limit at 10 000 survives 9900 levels in 16 MiB at -O0 and -O2.

### Determinism
- No `qsort`, no hashing or ordering by pointer value (`hash_ins` is "never by address"), no time, no random numbers
  in ncc1.
- Host compiler against builds with `-ftrivial-auto-var-init=zero` and `=pattern` and with `MALLOC_PERTURB_`, four
  flag sets: 244 outputs, all identical.
- Host-built against RV32 self-built ncc1 (running on the emulator) at -O2 over 55 files: identical;
  `run-selfhost --quick` at -O0 and -O2: fixed point.

### c-torture exclusions (131)
Every excluded test was run again with the current compiler and its reason checked against what actually happens.
**None hides a miscompile.** By kind: GNU vector types 40, nested functions 29, labels as values / computed goto 14,
structure members of variable size 8, overflow builtins on 64-bit or mixed types 8, `scalar_storage_order` 5,
`__builtin_setjmp` 4, other GNU extensions 5, `__int128` 2, decimal floating point 1, inline assembly 1,
`-finstrument-functions` 1; missing from the test support library, not from the compiler: `fscanf`/`freopen` 3,
`mmap` 2, libm 2 (`980709-1`, `ieee/mzero4`: both pass when `libc/math` is linked), a `gcc.dg` include we do not fetch 1
(`pr98304-2`: passes at every level when supplied); expectations about GCC itself 2 (`x > infinity` folded away, a
user-defined `llabs` ignored); complex division 3 (finding 7, a real limitation). The reasons that were stale or
imprecise ("enable when libm is merged", "needs the optimiser") were rewritten in d98e010.

## Exploited assumptions
- Signed overflow is **not** exploited by the value pass: ranges are mathematical bounds clipped to the width, `add` and
  `mul` wrap, comparisons are only rewritten when exact.
- `ivs` replaces `i < n` / `i <= n` / `i != n` by a pointer comparison. It needs `i0 < n` proven (constants or the guard
  in front of the rotated loop) for `<`; for `<=` it also assumes `n + 1` does not wrap (signed: overflow is undefined;
  unsigned `i <= UINT_MAX` is a legal infinite loop, but the rewrite also requires an access through the address in
  every iteration, so the program would have walked the whole address space first). With a scale other than 1 and
  several exits or a call it requires constant bounds far from wrapping. Assumption: no object wraps around the address
  space.
- LICM runs a load before the loop when the loop has no call and every path through the body reaches it: a fault moves
  ahead of volatile accesses made earlier in the first iteration.
- Alias model: object identity only, no type-based aliasing. Writes through pointers never reach `const` objects or
  string literals; indexing never leaves the object; distinct slots and symbols do not overlap (weak, alias, incomplete
  and function symbols are treated as unknown).
- Narrow arguments arrive extended to the parameter's declared type (RISC-V psABI, GCC does the same); only for
  parameters declared with that type in a prototype-style definition.
- Shift counts ≥ width are undefined before legalisation (never folded), modulo 32 after.
- `setjmp` by name only (finding 8).

## Not reviewed
- Not read: `legal.c`, `isel.c`, the colouring/coalescing/splitting half of `regalloc.c`, out-of-ssa, `optinline.c`,
  `opt64.c`, `optbase.c`, the front end (beyond fuzzing), the preprocessor, the driver, `nas`, `nld`.
- No generator for: struct layout of packed and over-aligned objects against GCC, string-literal merging, bit-field
  layout, the calling convention seen from the other side (`run-abi` links ncc objects with GCC objects; it was not
  run in this review).
- Not run here, because the shared job queue was saturated for the whole review: full c-torture, Csmith, c-testsuite,
  `run-abi`, the full `run-selfhost`, top-level `make check` (they need the container). Run instead, on our own
  toolchain: the regress suite at five flag sets, `run-errors`, `run-selfhost --quick`, and the generators above.
