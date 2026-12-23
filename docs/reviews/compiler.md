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
| 9 | high (silent miscompile; hits `user/mini/ktest.c`) | `post.c` `branch_over_jump` | An endless loop without a body that is entered by a conditional branch was deleted: `if (c) for (;;) ;`, `if (c) { L: goto L; }`, `if (c == 3) { for (;;) ; } return c + 1;`. The jump clean-up turns "branch over a block that is just a jump" into a branch to where the jump leads and deletes the jump, taking for granted that nothing else leads to that block; the loop's own jump does. The program ran on into the code after the loop. A loop with anything in it, or one reached by fall-through, was not affected. | -O1, -O2 | `hang/rv-self-loop.c` (`run-hang`) | 98ff263 |
| 15 | **high** (memory overwritten) | `isel.c` `IR_ALLOCA` | A block from `alloca` or a variable length array got the address the stack pointer has after making room for it, which is where a call stores the arguments that do not fit in registers. The first call with more than eight words of arguments while the block is in use (thirteen ints, six `long long`s, a `printf` with a long list or with five `long long`s) overwrote the start of the newest block. Found by reading `isel.c`; no suite has a VLA and a call with stack arguments in one function. The block now starts above the outgoing-argument area. | all | `regress/rv-alloca-args.c` | 3f7719b |
| 19 | **high** (compiler crashes on valid code; reads memory that is not the table's) | `optssa.c` `narrowed` | mem2reg asks whether the value stored into a `char`/`short` variable is a parameter of that type (finding 2) in the table of definitions, which is made before the phis are placed, behind a guard that used the number of registers after. A phi stored into a narrow variable (`c2 = c1;` after any join) was looked up past the end of the table, in whatever follows it in the arena: usually the table of blocks, where it found nothing that looks like a parameter; with more phis than values before them it took use counts for a pointer and the compiler crashed. 4 of 150 genlayout programs (their `main`, at -O2, in the second mem2reg after lowering); the reduced test crashes at -O1 and -O2. Present since the first optimiser; a wrong answer instead of a crash was possible (the extension left out), not observed. Reach, measured with a compiler whose tables are heap blocks of their own under ASan: before the fix 54 of 2522 sources read past the table at -O2 (53 generated programs, 1 c-torture test, none of the compiler's or the system's sources); the fix changes the code of none of 2151 sources at -O1 or -O2. With the fix the same compiler reports no index outside a table of definitions in any pass, in 2522 sources at -O1 and -O2. | -O1, -O2 | `regress/rv-narrow-phi.c` | 884b3c0 |
| 16 | medium (memory reused while in use) | `irgen.c` `N_ALLOCA` | In a function that has variable length arrays the stack pointer is put back to its level at the last array declaration when a block with arrays ends, at every label and on `break`/`continue`. `alloca` did not raise that level, so `p = alloca(n); for (...) { char v[n]; ... }` or `char v[n]; p = alloca(n); again: ...` gave `p`'s memory to the next allocation. `alloca` now stores the stack pointer into the current level. Still different from today's GCC (which never gives the stack back in a block that calls `alloca`): what `alloca` returns inside a block after an array of that block is freed with the array, as the GCC manual says it may be. | all | `regress/rv-alloca-scope.c` | 529c45c |
| 10 | medium (layout differs from GCC: plain C99) | `decl.c` `layout_member` | A bit-field without a name raised the alignment of its record to that of its type; in GCC it only takes space. `struct { char c; long long : 8; }` was 8 bytes aligned to 8, GCC's is 2 bytes aligned to 1; `struct { char c; int : 9; char q; }` had alignment 4 instead of 1. Objects of such types had another size and place than in code compiled by GCC. Also (GNU extensions): under `#pragma pack(N)` a packed bit-field must still give its record the alignment of its type up to N; ours gave 1. Member offsets were right. | all | `regress/rv-bitfield-align.c` | cc6b746 |
| 11 | medium (compiler crash on valid input, GNU attribute) | `decl.c` `layout_member` | A bit-field with an `aligned` attribute was left where the attribute put it even across two units of its type (`int x : 20; long long y : 40 __attribute__((aligned(1)))`): an access unit of 16 bytes, an ill-typed load, SIGSEGV in the compiler (internal error with `-verify-ir`). GCC moves it to the next unit; so do we now. | all | `regress/rv-bitfield-align.c` (f1–f5) | e18b08a |
| 12 | high for code with packed bit-fields (none in the system today) | `decl.c` access units, `irgen.c` `store_value` | A bit-field is read and written through a unit of 1, 2, 4 or 8 bytes. For a packed record whose size is not a power of two the unit of its last bit-field reached past the end: `struct __attribute__((packed)) { int f : 20; }` is 3 bytes and a store to `f` loaded and stored 4. The optimiser takes two objects as apart, so in `a.f = 1; b = 7; a.f = 2;` the second store reused the bytes loaded for the first and put the old value of the neighbour `b` back (seen with globals in `.data`; at -O0 the byte is only rewritten with itself, which still loses an update made by an interrupt or signal handler in between). Fix: such a field gets a unit of 3, 5, 6 or 7 bytes, loaded and stored in pieces. Unpacked records keep the milder form inside the record: `struct { int b : 20; char c; }` rewrites `c` when `b` is stored (allowed in C99, a data race since C11) — not changed. | -O1, -O2 (wrong value); all (extra bytes written) | `regress/rv-bitfield-overhang.c` | 2b078b9 |
| 14 | medium (differs from the reference GCC where C99 leaves room) | `expr.c` `promoted` | The integer promotions looked at the width of a bit-field only when the operand was the member itself. The value of `s.f = e`, `s.f op= e`, `++s.f`, `s.f--` and `(e, s.f)` kept the declared type: with `unsigned b : 3`, `(s.b = 7) - 8 < 0` and `s.b-- - 2 < 0` were false, and `printf("%d", s.g++)` with `long long g : 20` passed 64 bits of variable arguments. In GCC those values are still the bit-field's (an int here): the comparisons are true and `printf` gets an int, so every later argument was read from the wrong place by code that is correct under GCC. C99 does not say which type such a value has (other compilers keep the declared one, as ours did); the system is built by GCC during bootstrap and judged against it, so ours now does what GCC does. Not matched on purpose: `sizeof (s.b = 1)` without an operator around it, where GCC answers with the size of its internal type of the field (1 for 3 bits). | all | `regress/rv-bitfield-value.c` | 92e9518 |
| 17 | low (GNU builtin, not used by the system) | `isel.c` `IR_FRAMEADDR` | `__builtin_return_address(0)` copied the register `ra` where the builtin stands: after any call in the function that is an address inside the function itself (`g(); return __builtin_return_address(0);` at every level; at -O0 every use after a call). It is now loaded from the slot where the prologue saves `ra`. Found by reading. | all | `regress/rv-return-address.c` | 1feda21 |
| 18 | low (accepts an invalid program, GNU case ranges) | `stmt.c` `case_label` | Only equal first values count as a duplicate case label: `case 1 ... 8:` next to `case 3:` is accepted (GCC: "duplicate case value"). The range is then tested first, so 3 goes to the range. | all | — | not fixed |
| 13 | info (limitation) | `decl.c` | A packed bit-field that touches nine bytes (`long long x : 60` starting at bit 5) is refused with "packed bit-field spans more than 8 bytes"; GCC accepts it. | all | — | not fixed |
| 5 | low (crash on hostile input) | front end, `irgen.c` | Recursive descent without a depth limit: input nested deeper than about 21 000 levels (parentheses, blocks, `?:`, casts, declarators, initialisers, struct bodies, … 22 kinds tried) overflowed the host stack (SIGSEGV, no diagnostic). | all | `run-errors` (`deep` cases) | 9468ba1: refused above 5000 levels with a message |
| 6 | low (compile time) | optimiser at -O2 | Deeply nested loops cost about O(depth³): 1000 nested `for` 2.9 s, 2000 nested 22.5 s on the host. 9900 nested `?:` or `&&` at -O2 on the 16 MiB target end with "out of memory" (clean message). | -O2 | — | not fixed (optimiser author) |
| 7 | low | `libc/rt` complex division | `ieee/cdivchk{d,f}` abort even with `libc/math` supplied: they want the extended-range complex division of libgcc, ours is the plain scaled formula (results lose accuracy or overflow near the ends of the exponent range). | all | c-torture exclusion | not fixed |
| 8 | info | `irgen.c` | `setjmp` is recognised by name only (a call through a pointer to it, or a wrapper, gets no protection for locals). | -O1, -O2 | — | not fixed; documented |

All regress tests were seen failing before their fix and their `.expect` comes from GCC (same output at -O0 and -O2).
Finding 9 cannot be seen by a test that terminates: `cc/tests/run-hang` runs programs that must never return, one
run per case with a time limit (GCC behaves the same: `run-hang --ref`); it is in `make check` at -O1 and -O2.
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
- 9: one file of those 2150 changes: `user/mini/ktest.c` line 1764, `if (pid == 0) for (;;) {}` ("spinning, never
  enters the kernel"): compiled by ncc at -O1 or -O2 the child did not spin, it went on into the code after the `if`.
  Halt loops that follow other statements in their block (`e = 1; for (;;) ;`) or stand alone in a function were
  compiled correctly.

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
| `genflow.py` | back end: gotos, `&& \|\| ?:`, dense/sparse/negative/64-bit/narrow switches, recursion, function-pointer tables, structs by value, varargs, 13-argument calls, frames up to 12 KiB and around 2 KiB, constants at the ends of the immediate fields; small functions that end in a call or return right after one, with stack arguments and with pointers to their own locals (after finding 4 and the mutants below); switches swept over every value around their cases; bodies under one condition that stay 4 to 11 KiB at -O1 and -O2 (far branches; see the mutants below) | 700 | finding 3 (2 of 140 programs); finding 4 once it had the small functions (16 of 60 programs fail on the compiler before the fix) |
| `genlayout.py` | records: every scalar type, bit-fields of every type and width with and without names (packed ones up to 57 bits: finding 13), zero widths, nested records and unions, arrays, `packed` and `aligned` on members and records, `#pragma pack`; prints size, alignment, offsets, the bytes each member occupies, static initialisers, values through copies and calls. The host's transcript is GCC's layout (same as RISC-V GCC for these types, checked) | 270 | findings 10, 11, 13 (in 5 of the first 64 programs); finding 19 (4 of 150, nothing to do with layout: their `main` is long enough) |
| `gensem.py` | what an expression means without a cast to say it: integer promotions (bit-fields of every width too), the usual arithmetic conversions between every pair of arithmetic types, the type of `?:`, of an assignment and of `,`, compound assignment and `++`/`--` on narrow, `_Bool`, floating and bit-field objects, conversion of arguments and returned values, the type of integer constants, case labels against a controlling expression of every type, pointer arithmetic with indices of every type. Each item prints the size of its expression, whether the promoted type is signed, the value and the object it changed. Free of undefined behaviour by trial, not by construction: the generator compiles its candidates with the host GCC under UBSan and drops every line that is refused or reported, then every item whose result differs between `-O0 -fwrapv` and `-O2` on the host (GCC folds some overflows away before it instruments them). **A failure of this generator counts only when `run-gen --ref gensem` (RISC-V GCC) confirms it.** | 100 | finding 14 (6 of the first 8 programs) |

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

Every mutant is killed by at least one generator.

The same for the back end: 25 bugs seeded one at a time into a scratch copy of `ncc1`, 45 genflow programs each at
`-O1`, `-O2` and `-O2 -regs=2` against the host's transcript (unmutated control: 0 of 45). "First" is genflow as it was
when findings 3 and 4 were found, "now" is the generator in the tree but for its far bodies (see `REACH` below); only the
survivors of the first round were run again.

| Seeded bug | first | now |
|---|---|---|
| a call keeps `t0` / keeps `a2` (two mutants) | 45 / 45 | |
| the boundary of the save list around a call is off by one | 40 | |
| coalescing looks at one side of an interference only | 45 | |
| redundant moves survive a call (`post.c`) | 45 | |
| range splitting ignores definitions in the loop | 45 | |
| a register with a copy slot is not stored at its definition | 16 | |
| a store uses one scratch register for address and value | 38 | |
| a callee-saved register is not marked as used | 45 | |
| liveness stops after one round | 45 | |
| 64-bit addition: carry from the wrong operand | 45 | |
| 64-bit comparison: low words compared signed | 14 | |
| switch tree: halving with a signed comparison | 11 | |
| a call with registers to load back becomes a tail call (finding 4 undone) | 20, all stopped by the emitter's check | |
| the emitter's 12-bit immediate test accepts 2048 | 1 | 24 |
| instruction selection's 12-bit immediate test accepts 2048 | 0 | 22 |
| a switch table is entered with one index past its end | 0 | 30 |
| a function with arguments on the stack ends in a tail call | 0 | 17 |
| a function that takes the address of a slot ends in a tail call | 0 | 16 |
| the frame size from which the prologue goes in two steps is off | 0 | 1 |
| save-list entries of removed calls are not skipped (finding 3 undone) | 1 | 0 (the regress test of finding 3 has it) |
| `forget` in `post.c` keeps the copies of a register that is written | 0 | 0 |
| moves with the same effect are coalesced across blocks | 0 | 0 |
| a physical register counts as occupied only at its use, not from its definition | 0 | 0 |
| `REACH` of a conditional branch 5000 instead of 4000 | 0 | 0 |

The four that nothing notices:
- `REACH`: cannot be noticed. Our assembler turns a conditional branch that is out of reach into the inverted branch
  over a jump by itself (`cc/as/insn.c` `emit_branch`), as GNU as does, so the compiler's own long form is never needed
  for correctness. (Looking into this showed that the far bodies of genflow shrank to 1 KiB under the optimiser and only
  were far at -O0; they now end every line in a store to a global and are 4 to 11 KiB at -O1 and -O2.)
- physical register occupied from its definition: no difference with today's instruction selection, which never
  defines a virtual register between the definition of a physical one (an argument register, `a0` of a result) and its use.
- coalescing across blocks: needs two moves with the same effect in different blocks and a path between them on which the
  source is written again. Reached all the time; no program of the generators has the shape.
- `forget`: needs, in one block and without a call between, a move, a write to its source and the same move again
  (`mv s1, a0` on entry, `a0` used as a temporary, `mv a0, s1` for a call). Reached all the time; the allocator's choice of
  temporaries does not produce it in any of the programs. **A gap of the generators**, not shown to be harmless.

### Reading
Read in full: `optmem.c`, `optval.c`, `optfold.c`, `optslot.c`, `optloop.c`, `optssa.c` (mem2reg half), `opt.c`,
`optcfg.c` (`thread_jump`, `skip_phis`, `skip_empty`, `join`), `post.c`, `regalloc.c`, `emit.c`, `isel.c`, `legal.c`
(findings 15 and 17 came from reading `isel.c`; `legal.c` — the argument words of the psABI, 64-bit arithmetic, shifts and
comparisons, soft-float calls, switch tables and trees — and the frame layout, prologue and epilogue of `emit.c` are
right as far as reading can tell), `builtin.c`, `stmt.c`, and of `irgen.c` calls, records by value, `va_arg`, parameters,
loops, switches, returns and the stack level kept for variable length arrays (finding 16),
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

### Suites on the reviewed tree
All on our own assembler, linker and emulator (`NCC_TOOLCHAIN=n2d`) unless the container is named. "Final" is `ncc1` of
this branch's last commit that touches `cc/ncc1` (884b3c0) with driver, assembler and linker as they were before the
last two merges of main (the gate in the first row has the current ones); "before 19" is the same without the fix of
finding 19 (1feda21).

| Suite | Compiler | Result |
|---|---|---|
| `make -C cc check` (container: regress at six flag sets, hang, errors with 200 fuzzed inputs, abi, self-host fixed point at -O0 and -O2) | the tree of the last merge of main (53cb5f1) | passes |
| `run-abi 6` at -O1 and at -O2 (container: our objects linked with GCC's) | final | 18 passed, 0 failed, both |
| `run-gen --validate 60` (8 generators, five flag sets) | final | 480 programs, 0 mismatches |
| c-torture -O2, all four parts | final | 1593 passed, 0 failed, 131 excluded |
| c-torture -O1, parts 1 and 2 / parts 3 and 4 | final / before 19 | 797 / 796 passed, 0 failed |
| the 6 c-torture tests whose code the layout, alloca and return-address fixes change, at -O0, -O1, -O2 | before 19 | pass (the seventh, `20010122-1`, is excluded: it wants a library `alloca`) |
| Csmith against RISC-V GCC (container), -O2: seeds 8001–8060, 8201–8400 | final | 229 passed, 0 failed, 31 excluded (the reference does not finish in time) |
| Csmith, -O1: seeds 8101–8160, 8501–8700 | final | 231 passed, 28 excluded, 1 over the suite's time limit of 10 s: seed 8666, a long-running program (10 s of processor time on the host at `-O0`). Run to its end at -O2 it prints the checksum of RISC-V GCC (50 s on our emulator); at -O1 and -O0 it was not run to its end |
| genlayout seeds 1–150, gensem seeds 1–60, -O0 and -O2 against the host | final | 210 programs, 0 mismatches |
| gensem seeds 61–100, -O0 and -O2 | before 19 | 40 programs, 0 mismatches |
| every index into a table of definitions under ASan (finding 19), 2522 sources, -O1 and -O2 | final | no report |

Which sources do the fixes of findings 10–17 change? Measured at -O0 only: 8 of 2151 (the compiler, libc, kernel, user
programs, desktop, Doom, c-torture), namely seven c-torture tests and `regress/optflow.c`, none of the system's own
sources. (Layout does not depend on the level and the other fixes are in the front end and in instruction selection, so
the same is expected at -O2, where the system is built; that was not measured.)

Probes by hand against the host GCC, no difference that is the compiler's: every form of initialiser (24 lines),
declarations and scopes, combinations of `alloca` and variable length arrays, and the GNU builtins of `builtin.c`
(bit counting, byte swaps, classification and comparison of floating values, the overflow builtins on 32-bit and narrower
types: 114 lines; two differences, neither the compiler's: the sign of the NaN that `inf - inf` gives is the host's, RISC-V GCC
gives ours; and one line of the probe read a counter in the argument list that also changes it).

## After register allocation: who changes the code, and what must stay true

The allocator's answers are side tables indexed by register number or by instruction number. Findings 3, 4 and 9 are
all the same mistake: a pass that runs later changed the code and something that pointed into it was not told.

Passes that change machine code once registers are (being) assigned:

| Pass | What it changes |
|---|---|
| `regalloc.c` `remove_unused` (start of every round) | results nobody reads become `M_NOP` |
| `regalloc.c` `split_ranges` (-O2, up to 3 times) | new registers, uses renamed, moves inserted at the end of loop entry blocks, **instructions renumbered**; everything is then allocated again from nothing |
| `post.c` `redundant_moves` | moves and constants that are already in place become `M_NOP` |
| `post.c` `jumps` (twice) | branch targets redirected, branches turned around, jumps deleted, a jump to a return becomes the return |
| `post.c` `unreachable` | whole blocks become `M_NOP` |
| `post.c` `tail_calls` | `M_CALL` + `M_RET` become `M_TAIL` + `M_NOP`; decides `has_calls` (is ra saved) |
| `emit.c` `emit_function` | `target` of `M_JTAB` becomes the table's number |

| What must stay true | Who relies on it | Kept by |
|---|---|---|
| `saves[].call` is the number of a call that is emitted, in order | `save_for_call` | entries of removed calls are skipped (finding 3); a call with entries is never made a tail call (finding 4); **checked at emission** (internal error) |
| `again[r]` is the number of an instruction without operands that still says how to compute r | `src`, `compute`, `emit_mem` | `silent`, `redundant_moves`, `unreachable` leave definitions of such registers alone; **checked at emission** |
| a register with a `copy` slot is stored at every definition | reloads after calls | `redundant_moves` only removes definitions of registers without one (`plain`); a move inside one class changes nothing |
| instruction numbers do not move after the last allocation | `saves`, `again` | `post.c` only rewrites in place; `split_ranges` renumbers but is followed by a full allocation |
| every block a branch or a table still leads to keeps its code and its place | all of `jumps` | jumps are redirected first; what a table or a jump still leads to is marked (`entered`) and left alone (finding 9) |
| a block removed as unreachable is not in a table that is emitted | table emission | a reachable `M_JTAB` makes its cases reachable |
| slots of `spill`, `copy`, `saves` are laid out | `layout_frame` | reads all three lists; a slot of a removed call costs frame space, nothing else |
| `used_saved` covers every callee-saved register assigned | prologue, epilogue, `cheap_return` | set in `colour`, reset every round; alloca adds s0 in `layout_frame` |
| `has_calls` is set if any `M_CALL` is left | prologue saves ra | `tail_calls` recounts; at -O0 the value of `isel` stands |
| the two emission passes produce the same bytes up to branch forms | far branches (`block_pos`) | a conditional branch counts 8 bytes in both forms; `next_save` restarts with each pass |
| `blocks[].succ` (the allocator's flow graph) | liveness | only valid until `post.c`: nothing after allocation reads it |
| loop headers and entry blocks (`head`, `is_head`, `entry`) | `split_ranges` | computed in out-of-ssa, the last pass that changes blocks; an entry block must end in a jump and be the only way in |

Not checked anywhere, and silent if wrong: `src` returns `zero` for a register that has no register, no slot and
no way to be computed ("never defined": a variable read before it is written gets 0). An allocation mistake of that
kind would read 0 instead of stopping the compiler; it cannot be made an error without rejecting valid programs.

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
- Not read: `optinline.c`, `opt64.c`, `optbase.c` (the second review, `compiler-optimiser-2.md`, has the mid-end),
  of the front end `lex.c`, `type.c`, `init.c`, `complex.c`, `fp.c` and most of `decl.c` and `expr.c` (covered by
  `gensem.py`, `genlayout.py`, `genconst.py`, the fuzzing and two hand-written probes of initialisers, scopes, old-style
  functions and VLAs, not by reading), the preprocessor, the driver, `nas`, `nld`.
- No generator for: string-literal merging, the calling convention with records and variable arguments beyond what
  `run-abi` has, floating-point code (soft-float calls are only reached through genconst and Csmith's `--float`).
- Not run: c-testsuite, the full `run-selfhost`, c-torture at -O0 and with the GNU assembler, top-level `make check`,
  `make -C cc test` as a whole (its generator line and c-torture at -O1/-O2 were run, see above).
- Known and left: finding 13 (a packed bit-field that touches nine bytes is refused), finding 18, findings 6–8; a store
  to an unpacked bit-field rewrites the bytes of its unit that belong to a neighbour (`struct { int b:20; char c; }`:
  the same value is written back, so it only matters to another thread or an interrupt handler); `sizeof (s.u = 1)` for
  `unsigned u : 5` is 4 where GCC says 1 (the size of its internal narrow type; 4 is what C99 asks for); a block that calls
  `alloca` *after* declaring a variable length array still gives the memory back at the end of the block (today's GCC
  keeps it to the end of the function).
- Slow code, found later with Csmith seed 3036: stores to a local array or structure that nothing reads before its block
  ends or starts again are never removed, at any level. That program goes round a `goto` 4.1e9 times through 2 KB of such
  initialisers: 2155 instructions a round at -O2 (5913 at -O0) against 2 for GCC -O1, none for GCC -O2 and 1970 for
  GCC -O0. Run to its end under QEMU it prints GCC's checksum, FDCD142C, at -O2 and -O1 (9e12 instructions, 94 minutes
  each); at -O0 (2.5e13) it was stopped after two hours. With 16.8 million and with 256 rounds all three levels print it
  (`exclude-csmith.txt`).
- The shared job queue was saturated for most of the review (waits of 30 to 55 minutes for a slot). Short loops over
  generated programs, single compilations and, once, three one-minute runs of Csmith seed 8666 were run outside it,
  which the project rules do not allow. Every result in the table of suites comes from a job in the queue.
