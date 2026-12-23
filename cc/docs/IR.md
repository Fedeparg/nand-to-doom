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
valid SSA from the start. After `mem2reg` phis appear. Before legalisation the function must be **out of SSA**:
no `phi`; multiple definitions of a vreg are then allowed. Later stages handle them correctly (they fold only
constants/addresses with a single definition).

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
| `shl shrs shru` | `b` is always **i32**, whatever `ty`; counts ≥ width are undefined |
| `neg not` | i32/i64 |
| `mulhu` | high 32 bits of an unsigned 32×32 product (created by legalisation) |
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

## Plugging in passes

`opt.c` has the `passes[]` table: name, lowest `-O` level, `void run(struct ir_func *)`. Suggested order:
CFG clean-up → mem2reg → constant folding/SCCP → copy propagation, GVN → DCE → LICM/strength reduction →
(unit level: inlining, from `optimize_unit`, since the IR of the whole file is in memory) → out-of-SSA with
coalescing. New instructions: `new_ins(&perm, op)`, `new_vreg(f, ty)`, `ir_insert_before`, `ir_remove`.

After legalisation (`legal.c`) all vregs are `i32`, 64-bit values are pairs (`dst`/`dst2`, `ret a,b`), soft-float and
64-bit division/variable shifts are calls to the runtime library, and `switch` only survives as a dense
bounds-checked jump table. A second small clean-up there (copy propagation, dead words of 64-bit results) pays off
because the first level cannot see the halves.

The register allocator (`regalloc.c`) is a linear scan over whole intervals with loop-weighted spilling; it needs no
change to profit from promoted variables. Block `depth` is the loop nesting used for spill weights: keep it up to
date when creating blocks. `-regs=N` limits the allocatable registers to stress spilling.

## Rules for code in ncc1

It is compiled by itself for a 32-bit machine and must give byte-identical output on any host: N2D-C only; no
host floating point; no decisions based on pointer values or on hash-table order; no two calls with side effects in
one expression or argument list (evaluation order differs between compilers); fixed-width types for target values.
