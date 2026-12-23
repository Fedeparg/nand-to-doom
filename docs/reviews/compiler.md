# Compiler review (ncc1 + driver) — in progress

Reviewer did not write the code. Base: `main` at 44e6fd8. This file is rewritten as the review advances.

## Findings

| # | Severity | Where | What | Levels | Test | Fix |
|---|---|---|---|---|---|---|
| 1 | high (silent miscompile) | `optmem.c` `mem_analyse` | Escape analysis made one reverse-postorder pass. A loop-header phi was examined before the address computed later in the body (`p = &a[i]`) had its slot recorded, so the slot counted as not escaping: stores through `p` were invisible to load forwarding (and to dead-store elimination and LICM, which use the same answer). `for (...) { *p = 7; p = &a[i & 3]; } return a[0] + ...` returned the initial values. | -O1, -O2 | `cc/tests/regress/rv-escape-phi.c` | a6981c0 (two rounds) |
| 2 | high (silent miscompile) | `optssa.c` `narrowed`, `irgen.c` `gen_param` | mem2reg marked *any* parameter stored into a `char`/`short` variable as already extended by the caller. Once the value pass had dropped the cast in front of the truncating store, `int v; signed char c = (signed char)v;` read `c` back as the whole `v`. | -O2 | `cc/tests/regress/rv-param-narrow.c` | bfc3880 (the front end marks parameters whose declared type is narrow; mem2reg only checks) |

Both tests were seen failing before the fix (`cc/tests/run-diff`, -O0 as the reference) and their `.expect` comes from GCC.
With both fixes the assembly of ncc1's own sources, `libc/rt` and the regress suite is byte-identical to before at -O1 and
-O2, except for the two new tests: no code-quality cost.

## Method so far
- `cc/tests/run-diff file.c...`: each program at -O0, -O1, -O2, `-O2 -regs=2`, `-O1 -regs=3`; all transcripts must match
  (`--ref` adds GCC). With `NCC_TOOLCHAIN=n2d N2D_EMU=.../n2d-emu` it needs no container.
- Hand-written probes (escapes through phis, calls, integer casts; union / `memcpy` / pointer-cast punning with every
  narrow type and bit-fields; 20 loop shapes at INT_MAX / UINT_MAX / narrow counters / pointer loops).
- Code read in full: `optmem.c`, `optval.c`, `optfold.c`, `optslot.c`, `optloop.c`, `optssa.c` (mem2reg half), `opt.c`.

## Read and found sound (no finding)
- `optval.c` range analysis (`find_bits`), algebraic rewrites, comparison folding, store/load forwarding incl. merges and
  loop headers, branch facts; `optfold.c` against RV32M (division by zero, INT_MIN / -1, shifts, mulh);
  `optslot.c` splitting and dead stores; `optloop.c` LICM, induction variables, settle.

## Exploited assumptions (so far)
- Signed overflow is **not** exploited by the value pass: ranges are mathematical bounds clipped to the width, `add`/`mul`
  wrap, comparisons are only rewritten when exact.
- `ivs` replaces `i < n` / `i <= n` / `i != n` by a pointer comparison. It needs `i0 < n` proven (constants or the guard
  in front of the rotated loop) for `<`; for `<=` it also assumes `n + 1` does not wrap (signed: overflow UB; unsigned
  `i <= UINT_MAX` is a legal infinite loop, but the rewrite also requires an access through the address in every
  iteration, so the program would have walked the whole address space first). For a scale other than 1 with several
  exits or a call it requires constant bounds far from wrapping. Assumption: no object wraps around the address space.
- LICM runs a load before the loop when the loop has no call and every path through the body reaches it: a fault moves
  ahead of volatile accesses made earlier in the first iteration.
- Alias model: object identity only, no type-based aliasing. Writes through pointers never reach `const` objects or
  string literals; indexing never leaves the object; distinct slots/symbols do not overlap (weak, alias, incomplete and
  function symbols are treated as unknown).
- Narrow arguments arrive extended to the parameter's declared type (RISC-V psABI, GCC does the same); not assumed for
  old-style definitions.
- Shift counts ≥ width are undefined before legalisation (never folded), modulo 32 after.

## c-torture exclusions (131): audit not done yet
Suspects from the list alone (tests not yet opened or run): 10 entries "enable when libm is merged" (`fprintf-2`,
`printf-2`, `user-printf`, `loop-2f`, `loop-2g`, `980709-1`, `ieee/mzero4`, `ieee/cdivchk{d,f,ld}`) and `ieee/fp-cmp-7`
"needs the optimiser": both are merged, the reasons are stale. `pr92904` (objects aligned ≥ 32) is a missing feature.

## Not reviewed yet
`optinline.c`, `opt64.c`, `optcfg.c`, `optbase.c`, out-of-ssa, `legal.c`, `isel.c`, `regalloc.c`, `post.c`, `emit.c`, the
front end, the driver; generators (long long, floats, switch, frames, varargs/struct ABI vs GCC); front-end fuzzing under
ASan/UBSan; determinism; the optimiser branch `worktree-agent-a537c816eb4c95750`.
