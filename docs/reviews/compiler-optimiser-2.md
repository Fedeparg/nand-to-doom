# Second, independent review of the ncc1 optimiser

Scope: `cc/ncc1/opt*.c` and what they feed (`legal.c`, `isel.c`, `regalloc.c`, `post.c`, `emit.c`), as on `main`
at b32b3ba. The follow-up branch `worktree-agent-a537c816eb4c95750` (register-allocator compile time, inlining
limit, long branches) was already merged there, so it was reviewed as part of `main` (diff 3f9617c..99fd997).
Written without reading `docs/reviews/compiler.md`, its commits or its regress cases (`rv-*.c`); the last section
compares the two afterwards.

Method: for each pass, the invariant it relies on was written down and attacked, first by reading, then with small
C programs compared at `-O0` against `-O1`, `-O2`, `-O2 -regs=2`, `-O1 -regs=3` (and against the RISC-V GCC for
the cases that became regress tests). The CPU queue was saturated, so there was one full build, no c-torture and
no Csmith; two small generators replaced them (see "Generators").

## Findings, by severity

| # | Severity | Where | What | State |
|---|---|---|---|---|
| 1 | wrong code, -O1 and -O2 | `post.c` `tail_calls` | a call became a tail call although a caller-saved register was stored before it and reloaded after it: the function returned the callee's `a0`, and every later call of the function lost its save and reload too | fixed c8beecb, `regress/rv2-tail-save.c` |
| 2 | wrong code, -O2 | `optloop.c` `final_value` | `i < n` rewritten as `address != last address` although the test does not run in every iteration: `i` passes `n` and the loop runs off | fixed c2d64cb, `regress/rv2-iv-exit.c` |
| 3 | fault instead of waiting, -O2 | `optloop.c` `always_reached` | a load from an address that need not be valid hoisted out of a loop that may never get to it | fixed ed36932, no regress case possible (below) |
| 4 | compiler reads beyond a table, -O1 and -O2 | `optloop.c` `settle` | `du.def[]` indexed with a register made during the pass; a block pointer is then read as an instruction. No wrong code seen, but decisions depend on host pointers (IR.md forbids that; self-hosting relies on it) | fixed 5cad58a, shown by instrumentation |
| 5 | suspicion | `util.c` `clear` | arenas are zeroed through `uint32_t *` and read back as other types | not changed, see "Suspicions" |
| 6 | nits | several | see "Suspicions" | not changed |

Everything else that was examined held; the list of what was examined, and how, follows the four fixes.

## The four fixes

### 1. Tail call across a saved register (c8beecb)

The register allocator may keep a value that lives across a call in a caller-saved register and note in
`m->saves` that `emit.c` must store it before that call and load it back after. `emit.c` does that for `M_CALL`
only, and walks `m->saves` in order, expecting to meet every call listed. `tail_calls()` looked only at the two
instructions `call; ret` (a move into `a0` in between is "silent" when the allocator gave the value `a0`), so:

    int keep(int x, int c) { if (c) { clobber(); return x; } return 0; }

kept `x` in `a0`, and `call clobber; lw a0, slot; ret` became `tail clobber`: the result was whatever `clobber`
left in `a0`. Worse, `next_save` in `emit.c` never got past the entry of that call, so the calls after it in the
same function were emitted without their saves. Seen: `keep(5, 1)` gives 1515870810 at -O1 and -O2, 5 at -O0;
`later(22, 2)` (a second call after the tail call) gives 1515870811.

Fix: no tail call if `m->saves` has an entry for the call. The case checks 32-bit, 64-bit and indirect calls, a
later call in the same function, and that a real tail call is still made (`mixed`).

### 2. Loop test turned into an address comparison (c2d64cb)

`reduce()` replaces `i` by a pointer and, when nothing else needs `i`, the exit test `i < n` by
`q != base + n * scale`. That is valid when `i` takes every value up to `n` *and the test sees each of them*.
`final_value()` checked the first (step 1, start not beyond the end) but not the second:

    for (i = 0; ; i++) {
        if (checked[i] && !(i < n)) break;
        s += a[i];
    }

Here the comparison sits in a block that some iterations skip; with `checked[n] == 0` the pointer passes its end
value and `!=` never fires again. Seen: invalid memory access at -O2. The same hole existed for `<=`, for
constant bounds, for steps above 1 and for downward loops.

Fix: for ordered comparisons the block of the comparison must dominate every back edge (`==`/`!=` tests are left
alone: they mean the same on the address, up to the wrap-around rule below). The case has seven shapes and one
loop (`every`) that must still be rewritten.

### 3. Hoisted load that the loop may never reach (ed36932)

IR.md: "A load can [trap]: `always_valid` says when it may be executed early". For other addresses
`always_reached()` has to prove that entering the loop means executing the load. It asked that every exit come
after the load and that no inner loop *dominating* the load could spin for ever. Two shapes got through
(reproducers, complete; `-O0` waits for ever as written, `-O2` faulted with "invalid memory access" at the
hoisted `lw a2, 0(a0)`):

    #include <stdio.h>
    static volatile int never;
    static int *volatile nowhere;
    __attribute__((noinline)) static int spin(int *p)
    {
        int v = 0;
        for (;;)
            if (never) {            /* an iteration can go around the load */
                v += *p;
                if (v > 100)
                    break;
            }
        return v;
    }
    int main(void) { printf("%d\n", spin(nowhere)); return 0; }

    static volatile int never, go = 1;
    static int *volatile nowhere;
    __attribute__((noinline)) static int side(int *p)
    {
        int v = 0;
        do {
            if (!go)
                while (!never)      /* an inner loop beside the way to the load */
                    ;
            v += *p;
        } while (v < 100);
        return v;
    }
    int main(void) { go = 0; printf("%d\n", side(nowhere)); return 0; }

This is how a kernel or driver waits for a flag before touching what the flag guards, so it matters there even
though no test can show it: every exit is behind the load, hence every run that *ends* executes the load, and
the two compilers differ only on runs that do not end. That is why there is no regress case.

Fix: the load's block must also dominate every back edge of the loop and every block of an inner loop. Loads
that were hoisted for good reasons still are (`z1` in the probe: guarded `for` with `s += *p`).

### 4. `settle()` indexes the definition table with a new register (5cad58a)

`find_defs` sizes `du.def/blk/uses` for the registers that exist when the pass starts (`du.cap`). For
`while (n--)` (a branch directly on the phi) `settle()` makes a comparison in a new register and puts it in the
branch. When the same block steps a second header phi, the next `settle()` call starts with
`c = du.def[t->a]`, with `t->a` now ≥ `du.cap`. Shown with a `fprintf` before the lookup, in a scratch copy of
the file:

    static int f(int s, int m) { int n = m; while (n--) s += 2; return s; }

    settle: du.def[27] read, table has 27 entries, value 0x5f5074e0bd50, du.blk[0] 0x5f5074e0bd50

The entry read is the first word of the next array, a `struct block *`, then used as a `struct ins *`: `c->op`
is a byte of the block's `next` pointer, and if that byte happens to be a comparison opcode, `du.blk[c->dst]`
and the rest follow from other garbage. On the hosts tried the tests after it fail and nothing happens, and the
generated code is the same with and without the guard. But this is exactly what IR.md rules out ("no decisions
based on pointer values"), and a stage-2 compiler has other pointers than stage 1. Fix: `t->a < du.cap`.

The other users of the tables were checked for the same pattern: `pass_settle`, `opt64.c` (`low`, `high`,
`pass_expand64`), `optslot.c` (`slot_access`), `optssa.c` (`narrowed`), `reduce` and `optcfg.c` (`add_arg`) all
guard with the capacity or only look up registers that existed before the pass. `pass_rotate` indexes `renamed`
and `uses` only with registers of the block being copied.

## What each pass relies on, and how it was attacked

"Probes" are the hand-written programs listed under "Generators"; every one gives the same transcript at all
five flag sets after the fixes.

**Semantics the passes may assume** (IR.md, NCC1.md; SOFTWARE.md is silent on these): integer arithmetic wraps
and never traps, shifts by ≥ width are undefined before legalisation, there is no type-based aliasing, distinct
slots and slots versus symbols do not alias, a load may trap and may only move to where it would have run or to
where `always_valid` holds, volatile accesses keep their number and order, `setjmp` functions keep variables in
memory. No pass was found to assume more than this (finding 3 was the one that assumed less than "would have
run").

**mem2reg** (`optssa.c`). Invariant: a promoted slot is only ever loaded and stored whole, with its own memory
type; a narrow variable holds an extended value. A store of a narrow type gets an explicit extension unless the
value is a parameter of that very type (the ABI makes the caller extend it; after inlining the parameter is the
caller's argument, which irgen has converted). Attacked with narrow locals written through wider expressions,
K&R definitions and unprototyped calls, inlined narrow parameters, uninitialised reads on one path, unions and
address-taken locals (probes `pun1`, `inl1`; expression generator). Held.

**Out of SSA** (`optssa.c`). Each phi gets a register of its own that the predecessors write at their ends
(critical edges are split first) and that the block copies into the phi's register at its top. That is immune
to the lost-copy and swap problems by construction; whether the two copies disappear is the allocator's
business, and its coalescing is guarded by `written_while_live` on exact ranges. Attacked with swaps and
rotations of two, three and four variables in loops (32- and 64-bit), a conditional swap, a phi read after the
loop next to its successor value (lost copy), a loop with a `break` on a critical edge, and `-regs=2` and
`-regs=3` to force the copies into memory. Held.

**Value numbering, folding, forwarding** (`optval.c`, `optfold.c`, `optmem.c`). Invariants: a value number is
only reused where its definition dominates; folding equals the target (wrapping, RV32M division by zero and
overflow, shift counts, soft-float results as SOFTWARE.md §2 fixes them); a load is replaced by an earlier
store or load only if nothing in between may write there. `may_alias` works on (base, offset, size) with bases
slot / symbol / pointer; a slot whose address reaches a phi, a call, a stored value or arithmetic that
`find_ref` cannot follow (budget 12) is "escaped" and aliases every pointer; `calls_setjmp` escapes all slots;
calls write everything escaped or global. Use counts are heuristics only (they are "never too low"), so stale
counts cannot make wrong code. Attacked with the expression generator (every operator on eight integer types,
run-time value against folded constant), the memory generator (two pointer parameters that may be the same
object, globals, escaping and non-escaping locals, overlapping accesses of sizes 1, 2 and 4 through unions,
loops, branches, calls that write behind the function's back, whole-object copies), and probes for block-scope
`extern` (same symbol object), bit-fields, punning and volatile. Held.

**Split slots, dead stores** (`optslot.c`). Invariant: every access to the slot has a known constant offset and
the parts accessed form disjoint or identical ranges (parts that overlap stay in the old slot); volatile and
incoming slots and `setjmp` functions are left alone. A store is dead if a later store *of the same block*
covers it with no may-alias load, copy or call in between, or if it writes a slot that does not escape and that
no load or copy anywhere reads; volatile stores stay. Attacked with the memory generator and with structs read
whole after being written piecewise. Held.

**CFG clean-up and rotation** (`optcfg.c`). Invariants: phis are updated for every retargeted edge; a block is
only skipped if the phis of the target can tell the new predecessors apart (`skip_phis` refuses when a
predecessor already reaches the target); jump threading through `value_from` only uses values that the edge
determines; rotation copies a header whose results nobody outside reads. The lazily computed definition table
(`known`/`need_defs`, new in the follow-up) is rebuilt whenever a transformation that reads it has run after
instructions were added; `add_arg` keeps the counts conservative in between. Attacked with dense, sparse,
negative, unsigned, 64-bit and narrow `switch`es, loops with `continue`, early returns and multiple latches.
Held.

**Inlining** (`optinline.c`). Invariants: the callee is finished and in SSA; registers, slots and blocks are
renamed one to one; parameters are the argument registers (already converted by the caller); `ret` becomes a
jump with a phi argument; a callee that never returns leaves `rest` with a defined zero. The new limits
(`TINY/SMALL/MEDIUM/SPREAD/ONCE`, `s->ncalls`) only decide *whether*, not *how*. Attacked with narrow, aggregate
and K&R parameters, recursion, callees with switches and loops, a callee called once from a loop. Held.

**LICM** (`optloop.c`). Invariants: only pure instructions with invariant operands move; a load also needs no
may-alias store or call in the loop and either `always_valid` (a slot or symbol access inside the object) or
`always_reached`. Zero-trip loops: tested with a null pointer and `n == 0` (`z1..z3`), nothing is loaded before
the guard. Finding 3 was the hole.

**Induction variables** (`optloop.c` `reduce`). Invariants: `x = phi(x0, x + c)` with a constant step in the
loop itself; addresses `inv + x * scale` become pointers that advance by `c * scale`, which is exact modulo 2^32
whatever wraps; replacing the *test* needs more: for `!=` the address reaches its end value when `x` does, and
not earlier unless the product wraps, which is excluded either by constant bounds (`no_wrap`) or by "the loop
has one exit, no call, and accesses every address on the way" (a loop that long would touch all of memory);
for `<`/`<=` additionally step 1 (or constant bounds), a start not beyond the end (constants, or the same
comparison guarding the preheader), and, since finding 2, a test that runs every iteration. Attacked with 17
shapes: narrow counters that wrap (`unsigned char`, `unsigned short`), counters starting near `UINT_MAX`, `<=`,
downward loops, steps 2 and 3 with `<` and `!=`, nested loops, counters read after the loop, two scales on one
counter. Held after the fix.

**settle / sink / bases / frequencies** (`optloop.c`, `optbase.c`, `optcfg.c`). `settle` (runs at -O1 too)
moves the increment next to the last use so phi and step share a register; correct if no use of the old value
follows the step (checked by `reads` over the block). Finding 4 was a memory-safety bug there, not a logic one.
`bases` makes `hi` values and attaches `%lo(sym+off)` to loads and stores; `isel` (`indexed`, `sel_memory`)
pairs them with the same symbol and offset, and value numbering does not run afterwards. Frequencies only steer.

**Legalisation and 64-bit expansion** (`legal.c`, `opt64.c`). Checked by reading and by the generators at
`-regs=3`: pairs of halves, carries, variable 64-bit shifts with counts 0, 31, 32, 63, comparisons split into
branches, switch lowering (range check before the table, unsigned bias), soft-float comparison conventions
including NaN, misaligned accesses split into pieces. Held.

**Instruction selection** (`isel.c`). A comparison is fused into its branch at -O1/-O2 when all its uses are
branches and both operands have a single definition: in code that was in SSA form the comparison dominates the
branch and its operands dominate the comparison, so no path from the comparison to the branch redefines them
(a path that did would give a path to the branch avoiding the comparison). Held.

**Register allocation** (`regalloc.c`). Invariants: positions 2i (read) and 2i+1 (write), ranges with holes; two
ranges share a register only if they never overlap, or were coalesced and neither is written while the other is
live; a range across a call gets a callee-saved register, or a caller-saved one with a store before and a load
after each call it crosses (`m->saves`, sorted by call), or memory; `t5`/`t6` are never allocated; halves of a
64-bit value are independent registers; a range split around a loop is loaded in the loop's preheader.
Attacked with
`-regs=2,3,5`, values across direct, indirect and variadic calls, 64-bit values across calls, struct returns,
`setjmp`/`longjmp` (variables stay in memory), ten arguments, and both generators at `-regs=3`. Finding 1 was
in the consumer of `m->saves`, not in the allocator. The restructured `build_ranges`/`find_liveness` of the
follow-up compute the same sets (compared by reading, and by regress at `-regs=2`).

**Post pass and emission** (`post.c`, `emit.c`). `redundant_moves` works inside one block and forgets what it
knows at calls; `jumps` threads to the final destination and duplicates short returns only when few registers
are restored; `unreachable` walks the graph from the entry through every branch target; `tail_calls` requires no stack arguments, no
variadic frame, no `alloca`, no `setjmp`, no slot address in a register (and, now, no saved register).
Branch reach: both passes count every conditional branch as 8 bytes and `REACH` is 4000 bytes, so the estimate
can only be too large and a short form is never chosen wrongly; a program with 22 functions whose bodies
straddle the limit from both sides ran correctly, with far branches in the output where expected.

## The follow-up diff (3f9617c..99fd997)

Reviewed as code about to be merged, hunk by hunk. No defect found; the things that could have gone wrong and
did not:

- `opt_did` and the `after` column: a skipped clean-up pass is only one whose input cannot have changed
  (`DID_SPLIT` gates the second mem2reg/value/cfg, `DID_STORES` the dce after dead stores, `DID_LOOPS` the loop
  passes). A slot that became promotable for another reason than splitting is no longer promoted at this stage:
  a missed optimisation, not an error.
- `find_defs_room` and optval's `grow()` (`nvregs + nvregs/4 + 32`): every index is compared with the capacity
  before use in `optval.c`; finding 4 is the one place in the passes where that was not so, and it predates the
  diff.
- Lazy definitions in `pass_cfg`: see above.
- `estimate_frequencies()`, inlining limits: heuristics.
- `emit.c`: the unchecked `str()`/`num()` appends have room by construction (`mnem()` reserves a whole
  instruction first, symbol names go through the checked `buf_puts`); conditional branches are sized pessimistically in both passes; the
  first pass's output is kept only when the whole function is below `REACH`.
- `regalloc.c`: the same ranges and liveness, computed with less work; `call_save.slot` is an `int16_t` (nit
  below).

## Suspicions and nits (not proven, not changed)

- **`util.c` `clear()`** zeroes arena memory as `uint32_t`, and the memory is then read as pointers, bytes or
  64-bit values without an intervening store of that type. With the host GCC at -O2 that is formally an
  effective-type violation. It cannot bite today (the stores and the reads are in different functions and
  translation units, and ncc1 itself has no type-based aliasing), but an LTO or inlining host build could, and
  the failure would be a host-dependent compiler. `memset` would be safe; the comment says the loop is there
  for speed under self-hosting, so the cheap answer is `unsigned char` stores or a `memset` call measured once.
- **`struct call_save.slot`/`reg` are `int16_t`**: a function with more than 32767 slots would wrap silently;
  nothing checks. Unreachable in practice.
- **`no_wrap()`** ignores the constant `add` of an inclusive bound; the margin (2^28 / scale) makes that
  harmless.
- **Alias analysis identifies globals by `struct symbol`**: sound as long as the front end has one symbol per
  object. Tested for redeclarations, block-scope `extern` and `__attribute__((alias))` (a store through one
  name, a load through the other, in straight code and in a loop): correct at every level. It stays an
  assumption about the front end that nothing in `optmem.c` can check.
- **Narrow parameters are trusted to arrive extended** (psABI). Code called from assembly or from a compiler
  that does not extend would break; ours and GCC both extend.
- **Split slots** looks at `is_volatile` of the slot, not at `INS_VOLATILE` of single accesses (a volatile
  access through a cast to a non-volatile local): such an access goes through a pointer, the slot escapes, and
  it is not split. Harmless.
- Missed optimisations seen on the way: a `call` that falls through into a block holding only `ret` is not a
  tail call; the second mem2reg is skipped unless a slot was split.

## Generators and probes

Kept in `cc/tests/gen/`, next to the first review's generators (which I had not seen when writing these; see the
last section). `run-gen` picks them up like the others, so `make -C cc test` runs them, validated on the host
under ASan/UBSan first:

- `rv2_expr.py SEED`: random expressions over `signed/unsigned char`, `short`, `int`, `long long` without
  undefined behaviour (shift counts masked, divisors forced non-zero, no signed overflow), each evaluated on
  values read from volatile objects and again on the same values as constants; a `MISMATCH` line appears when
  run time and folding disagree.
- `rv2_mem.py SEED`: random loads and stores of three sizes into six objects that may coincide (see "Value
  numbering" above). What it adds to `genmem.py`: accesses of different widths that overlap partly, through
  unions.

Run: seeds 0–62 (expressions) and 0–63 (memory) before the fixes, 100–124 of each after them, at `-O0` against
`-O1`, `-O2`, `-O2 -regs=3`: no difference, no mismatch. Neither generator found any of the four findings: those
came from reading the code and writing the program that the missing condition allows. A generator of loops
with exits that some iterations skip, and of calls in tail position after live values, would have.

Probes (scratch, not kept): block-scope extern and inlining; six kinds of `switch`; store/load forwarding with
overlaps, unions and bit-fields; zero-trip loops, invariant loads next to aliasing stores, 17 induction
variable shapes; allocation around calls, 64-bit values, varargs, `setjmp`, struct by value; inlining of
narrow, aggregate and K&R parameters; type punning and escaping addresses; functions around the branch reach.

## Checks run on the final tree

After merging `main` (bbdb973, which brought the first review's second batch) and rebuilding:

    NCC_TOOLCHAIN=n2d N2D_EMU=<n2d-emu> NCC1_FLAGS=<flags> cc/tests/run-regress
        flags "", -O1, -O2, "-O2 -regs=2", -regs=2: 24 passed, 0 failed, each
    NCC_TOOLCHAIN=n2d N2D_EMU=<n2d-emu> [NCC1_FLAGS=-O2] cc/tests/run-selfhost --quick
        5 files identical, 0 differ (default flags and -O2)
    NCC_TOOLCHAIN=n2d N2D_EMU=<n2d-emu> cc/tests/run-gen --validate 6 100 rv2_expr rv2_mem
        12 programs clean on the host under ASan/UBSan, 0 mismatches at five flag sets

Before the fixes, with the compiler of `main` at b32b3ba: `rv2-tail-save` fails at -O1 and -O2 (`got
'1515870810 0' want '5 0'`), `rv2-iv-exit` at -O2 (`run rc=-11`). Both `.expect` files come from the RISC-V GCC
(`--update`).

Not run, for lack of CPU: `make -C cc check` as a whole (run-abi, run-errors, the GNU-binutils variants),
c-testsuite, c-torture, Csmith, the full self-host, the other generators, the benchmarks.

Reach of the three changes left on this branch (all in `optloop.c`), measured as the first review did: the 60
files the self-host check compiles (ncc1's own sources, the test library, `libc/rt`, the regress suite) at -O1
and -O2 with `main`'s `optloop.c` and with this one: 120 assembly files, **119 identical**; the one that changes
is `rv2-iv-exit` at -O2. So nothing we compile there has the shapes of findings 2 and 3, and the fixes cost
nothing on it. The kernel, the desktop and Doom were not compared.

## Not covered

Floating-point folding beyond what the regress suite and `unit/fptest` already do; `_Complex`; VLAs and
`alloca` under optimisation (only read); bit-field code generation beyond one probe; the front end and irgen.

## Overlap with the first review

Read only after everything above was committed (2f7f887): `docs/reviews/compiler.md` as on `main` at bbdb973, its
commits, regress cases (`rv-*.c`) and generators. It had grown to eight findings while this review ran, and its
second batch was merged into `main` in the meantime.

**What both found**

- *Tail call across a saved register*: its finding 4 (a3a7e3a, `rv-tail-saved.c`), finding 1 here (c8beecb,
  `rv2-tail-save.c`). Found independently within the same hour, and fixed with the same function under the same
  name. On merging `main` I kept `main`'s version of `post.c`; this branch no longer changes that file.
  `rv2-tail-save.c` stays as a second, smaller case for the same bug; `rv-tail-saved.c` covers more shapes
  (pointers, structs, a loop), so mine adds little beyond having been written without knowledge of the other.
- *Later calls losing their saves*: what I described as the second effect of finding 1 is the mechanism of its
  finding 3 (7c31a10: `emit.c` now skips the entries of calls that are gone). I saw the mechanism but not its
  other trigger, a call removed as unreachable after allocation: I read `unreachable()` and judged it sound on
  its own, without asking what else still refers to the removed instructions. That is a miss of this review.
- The follow-up diff: both read it whole, neither found anything in it.
- The same list of assumptions the optimiser exploits (wrap-around arithmetic, the `<=` and scale rules of
  `ivs`, identity-only aliasing, narrow arguments extended by the caller, shift counts).

**What only this review found**

- Finding 2 (ordered loop test that some iterations skip). The first review read `optloop.c` in full, ran 900
  `genloop` programs and lists induction variables as sound; `genloop` has `break`/`continue` under data
  conditions, but the counter's own ordered test always runs every iteration.
- Finding 3 (load hoisted out of a loop that may not reach it). The first review states the rule as the code
  should have had it ("every path through the body reaches it") and records only the reordering against earlier
  volatile accesses as an exploited assumption; the code let through paths that go around the load, or wait
  beside it, without leaving the loop. No terminating program can show this, so no generator would.
- Finding 4 (`settle()` reading beyond the table). The first review ran ncc1 under ASan+UBSan over 1770 files
  and with perturbed allocators without a report. Neither can see this: the tables are consecutive pieces of
  one arena chunk, so the read stays inside a live `malloc` block and returns a valid pointer of the wrong kind.
  An arena with red zones between allocations (a debug build of `arena_alloc`) would have.
- The passes the first review lists as not read (out-of-ssa, `optinline.c`, `opt64.c`, `optbase.c`, `legal.c`,
  `isel.c`, the colouring half of `regalloc.c`) were read here; no finding in them.
- The `clear()` suspicion.

**What only the first review found**

- Its 1 (escape analysis in one pass, a6981c0) and 2 (any parameter taken as extended, bfc3880) were fixed
  before the tree I reviewed, so I read and tested the fixed code and could not have found them. For 1 I
  checked that two rounds are enough: a base only propagates through `add`/`sub`/`copy`, whose operands are
  defined earlier in reverse postorder, and a phi never gets a base (it makes the slot escape), so the first
  round completes `slot_base` and the second sees every escape.
- Its 3 (saves of a removed call), as said above.
- Its 5 to 8 (nesting depth in the front end, compile time of deep loop nests, complex division, `setjmp`
  recognised by name only) are outside what I looked at; 8 qualifies my "`setjmp` functions keep variables in
  memory": true only for calls spelled `setjmp`.
- Generators validated on the host under sanitizers and scored by seeded bugs, a fuzzed front end, a
  determinism check, the audit of the c-torture exclusions. Mine had no mutation score.

**What neither did**: c-torture, Csmith, c-testsuite, `run-abi` and the full self-host on the final tree (the
queue was saturated for both); mutants in the back end; a generator for loops whose exit test is conditional or
for loops that are meant not to end.
