# ncc1 intermediate representation

Audience: whoever writes optimisation passes or another back end. Definitions are in
`cc/ncc1/ncc1.h` (section "IR"), helpers in `cc/ncc1/ir.c`.

    text → lex.c → decl/expr/init/stmt.c (typed AST, one external declaration at a time)
         → irgen.c → [IR of the whole unit in memory]
         → opt.c: optimize_unit → optimize_func (pass list)
         → per function: legal.c → isel.c → regalloc.c → emit.c → assembly text

See it with `ncc1 -dump-ir x.i` (after the passes) and `-dump-ir=2` (after legalisation, followed by the
assembly). `-verify-ir` runs the verifier after irgen, after every pass and after legalisation; the test
runners always use it.

## Functions, blocks, instructions

`struct ir_func` owns a list of `struct block` in **layout order** (`blocks` … `lastb`); the first is the entry
and has no predecessors unless the program loops back to it. Each block is a doubly linked list of `struct ins`
ending in exactly one terminator. `ir_cfg(f, arena)` prunes unreachable blocks, renumbers `id` densely and fills
`preds/npreds` (a block that branches twice to the same target counts once). Call it after changing the CFG;
the pass driver also calls it after every pass. Successors: `ir_nsuccs(b->last)`, `ir_succ(b->last, i)`.

**Values** are virtual registers `v0…` numbered per function, with a type in `f->vtypes[v]`:
`i32`, `i64`, `f32`, `f64`. Pointers, `_Bool`, `char` and `short` values are `i32`; narrow integers are held
**already extended** according to their C type (casts emit `sext8/zext8/sext16/zext16`). `f32/f64` constants are
IEEE bit patterns in `imm`; fold them with `fp.c`, never with host floating point.

**Operands are always vregs** (`a`, `b`, call arguments). Constants and addresses are instructions of their own
(`const`, `slot`, `sym`): passes treat everything uniformly, and instruction selection folds single-definition
constants/addresses back into immediates and addressing modes, so do not worry about "wasting" vregs on them.

**Slots** (`f->slots`) are the function's memory objects. The front end gives every parameter, local variable and
statement-level temporary (`&&`, `?:`, struct call results) a slot and accesses it with `slot` + `load`/`store`.
`slot.mty` is the scalar memory type, or `MT_NONE` for aggregates. `is_volatile` marks volatile objects.

### SSA status

irgen output has **exactly one definition per vreg** and needs no phis (joins go through slots), i.e. it is
valid SSA from the start. After `mem2reg` phis appear. The function stays in SSA form through legalisation, until
`out-of-ssa`, the last pass: from there on vregs may have several definitions, and instruction selection folds
only constants and addresses with a single one.

## Instructions

`ty` = type of the result, `aty` = type of the operands where it differs, `mty` = memory type,
`imm` = 64-bit immediate, `loc` = source position.

| Op | Meaning |
|---|---|
| `const` | `dst = imm` |
| `slot` | `dst = &slots[slot] + imm` |
| `sym` | `dst = &sym + imm` (data or function address) |
| `copy` | `dst = a` |
| `add sub mul divs divu rems remu and or xor` | i32/i64; wrap-around. Division by zero / overflow behave as RV32M: not UB in the IR, never trap |
| `shl shrs shru` | `b` is always **i32**, whatever `ty`; counts ≥ width are undefined (modulo 32 once legalised) |
| `neg not` | i32/i64 |
| `mulhu mulhs` | high 32 bits of an unsigned or signed 32×32 product |
| `hi` | `%hi(sym + imm)`, only after `bases` |
| `fadd fsub fmul fdiv fneg` | f32/f64, round to nearest even; not associative, no `x+0 → x` |
| `eq ne lts les ltu leu` | operands of type `aty` (i32/i64), result i32 0/1. `>`/`≥` are swapped operands |
| `feq fne flt fle fgt fge` | operands f32/f64; false on NaN except `fne` |
| `sext8 zext8 sext16 zext16` | i32 → i32 |
| `sext zext trunc` | i32 → i64, i64 → i32 |
| `stof utof ftos ftou` | integer (`aty`/`ty`) ↔ float; float → integer truncates |
| `fconv`, `bitcast` | f32 ↔ f64; same-size reinterpretation |
| `load` | `dst = mty[a + imm]`; narrow types extend to i32. `align` = log2 of the known alignment |
| `store` | `mty[a + imm] = b` (narrow types truncate) |
| `memcpy` | copy `imm` bytes from `b` to `a`; regions are disjoint or identical |
| `memzero` | clear `imm` bytes at `a` |
| `call` | `dst = sym(args)` or `(*a)(args)`; `x.call` has args, types, `nfixed` (arguments before `...`), `variadic` |
| `param` | `dst` = IR parameter number `imm`; only in the entry block, before other code |
| `vastart` | address of the first variadic argument |
| `alloca` | `dst` = new 16-aligned block of `a` bytes; `stacksave`/`stackrestore` bracket VLA scopes |
| `frameaddr` | frame address (`imm` 0) or return address (1) |
| `phi` | `x.phi`: `args[k]` when coming from `preds[k]` |
| `jmp` / `br` / `switch` | to `t` / `a != 0 ? t : f` / sorted `cases`, default `t` |
| `ret` | `a` of type `aty`, or nothing |
| `trap` | unreachable; `ebreak` |

Flags: `INS_VOLATILE` (load, store, memcpy, memzero) — must be neither removed, duplicated, merged nor reordered
with other volatile accesses or calls. `ir_is_pure(i)` tells whether an instruction can go when `dst` is unused.
`ir_uses(i, fn, ctx)` visits every operand (and lets `fn` rewrite it).

Aggregates never travel in vregs. irgen already applies the ILP32 rules: a struct of ≤ 4 bytes is passed as an
`i32`, 5–8 bytes as two `i32` (or one `i64` if 8-aligned), larger ones by address of a caller-made copy; a hidden
first `i32` parameter carries the address for results > 8 bytes. So a pass sees only scalars in calls.

## Memory model for passes

- A slot whose address is used only by `load`/`store` as operand `a`, with `imm` offset 0 and always the slot's own
  `mty`, not volatile, is promotable. Parameters arrive as `param` + `store`, so they promote like locals.
  Temporaries are reused between statements with the same `mty`; that is harmless for promotion.
- **`f->calls_setjmp`**: do not promote slots (or keep values in registers across calls) in such functions.
- `f->has_alloca`: the frame uses `s0`; `alloca` must not be moved across `stacksave`/`stackrestore`.
- Distinct slots, and slots versus symbols, do not alias. An escaped slot (address stored, passed, or used in
  arithmetic) aliases anything reached through a pointer. No type-based aliasing is promised by the front end:
  assume `char`-like behaviour unless you add the information.
- Loads through a null or wild pointer are undefined in C, but the kernel reads device registers through constant
  addresses: those accesses are `volatile`.

## The passes

`opt.c` has the tables: name, lowest `-O` level, `void run(struct ir_func *)`, `edges`, `after`. `-O0` runs none of
them, `-O1` the short list, `-O2` everything. Internal interfaces are in `opt.h`. After every pass the driver resets
`tmpmem` (scratch memory) and, with `-verify-ir`, runs the verifier. A pass that changes edges calls `ir_cfg` itself or
sets `edges`, and the driver does. Passes with `after` only run if an earlier one set one of these `DID_` bits in
`opt_did`: splitting slots, removing stores and having loops are what the clean-up passes below wait for.

1. **On the IR as generated**, one function at a time, callees before callers (`bottom_up`), memory `perm`:
   cfg, rotate (loops test at the bottom), mem2reg, value, dce, cfg; at -O2 inlining, then mem2reg to cfg once more.
2. **At code generation**, memory `bemem`: `expand 64` (-O2: branches on 64-bit comparisons and variable 64-bit
   shifts become 32-bit code; not earlier, because it makes functions look too big to inline), then `legalize`,
   which works on SSA form and splits phis too.
3. **On the legalised IR** (`opt_lowered`): value, dce, cfg; at -O2 split slots, mem2reg, value, dead stores, dce, cfg,
   licm, ivs, value, dce, cfg; then settle, bases, frequencies, out-of-ssa.

| File | Passes |
|---|---|
| `optcfg.c` | `cfg`: folded branches, empty blocks, merging, simple jump threading; `rotate`; `frequencies`; loops and dominators |
| `optssa.c` | `mem2reg`; `out-of-ssa` (copies on split edges, which the register allocator coalesces) |
| `optval.c` | `value`: folding, copy propagation, algebra, dominator-based value numbering, forwarding of stores and loads; `dce` |
| `optfold.c` | the arithmetic of the target, on constants |
| `optmem.c` | what a load, a store or a call may touch |
| `optslot.c` | `split slots`: parts of arrays and structs become slots of their own; `dead stores` |
| `optinline.c` | inlining and the order of functions |
| `opt64.c` | `expand 64` |
| `optloop.c` | `licm`; `ivs`: pointers instead of indices, and the loop test rewritten to use them; `settle`: increments next to their last use |
| `optbase.c` | `bases`: which constants and symbol addresses get a register, and where it is loaded |

Rules a pass has to respect, besides the ones above:

- `const`, `slot` and `sym` are leaves: they sit in the entry block, once per value, and cost nothing there, since
  instruction selection folds them into their users. `bases` is what decides otherwise, by making a `copy` (or `hi`) of
  one; **value numbering must not run after it**, or the copies are propagated away.
- In legalised IR `shl shrs shru` take the count **modulo 32**, like the instructions; before, counts ≥ width are undefined.
- `mulhs`, `mulhu`: high word of a 32×32 product. `hi`: `%hi(sym + imm)`; a load or store whose `sym` is set adds the
  `%lo` part of `sym + imm` to its address operand. Only `bases` creates it, after everything that looks at addresses.
- A `phi` made from a slot has its `mty`: the value is known to be extended accordingly.
- `INS_PURE` on a call: no side effects and no access to memory (runtime arithmetic); it can be merged or removed.
- `align` is what the front end believes. A known offset in an object can disprove it: it is lowered then (and
  legalisation splits the access), never raised.
- A division must not be moved to where it would not have run only because it is expensive: it cannot trap. A load
  can: `always_valid` says when it may be executed early.
- Block frequencies: 256 is once per call. They are estimates from the shape of the graph and only steer choices.

The register allocator needs nothing from the passes but `freq` and the loop headers (see [NCC1.md](NCC1.md)).

## Rules for code in ncc1

It is compiled by itself for a 32-bit machine and must give byte-identical output on any host: N2D-C only; no
host floating point; no decisions based on pointer values or on hash-table order; no two calls with side effects in
one expression or argument list (evaluation order differs between compilers); fixed-width types for target values.
