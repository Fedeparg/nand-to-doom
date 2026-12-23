# Compiler review (ncc1 + driver) — WIP, interrupted before any test was run

Status: orientation only. No finding is confirmed, no test was executed, no fix was made.
The host toolchain build in this worktree (`make -C cc all`) was stopped half-way (ncc1 not linked).

## Read so far
- `cc/docs/IR.md`, `cc/ncc1/opt.h`, `cc/ncc1/opt.c`, `cc/ncc1/optmem.c`, `cc/tests/{Makefile,run-regress,harness.py,batch.py}`,
  `cc/tests/exclude-c-torture.txt`.

## Notes from reading (unverified; to be turned into tests)
- `optmem.c` alias model uses object identity only, no type-based aliasing: char pointers, unions and `memcpy` punning
  should be safe by construction. Escape analysis looked sound on a first read (phi of a slot address, pointer→integer
  arithmetic other than add/sub all escape). `calls_setjmp` makes every slot escape.
- Assumptions it does exploit (candidates for the exploited-UB list): writes through a pointer never reach a
  `const`-qualified object or a string literal (`constant_object`); out-of-bounds indexing never leaves the object;
  distinct slots / symbols never overlap (weak, alias, incomplete and function symbols are treated as unknown).
- IR-level division by zero / overflow is defined as RV32M, shifts ≥ width are undefined before legalisation,
  modulo 32 after: check constant folding (`optfold.c`) against the target for both.

## c-torture exclusions (131) — first pass over the list, tests not yet opened
Plausible on their face: GNU extensions (nested functions, labels as values, vector types, scalar_storage_order,
`__builtin_apply`/`setjmp`/`va_arg_pack`, VLA struct members, cast to union), `__int128`, decimal FP, x87 asm.
To verify, suspicious as possibly stale or disguised:
- `ieee/fp-cmp-7` "needs the optimiser" — the optimiser is merged now; should be re-enabled or re-justified.
- 10 entries "enable when libm is merged" (`fprintf-2`, `printf-2`, `user-printf`, `loop-2f`, `loop-2g`, `980709-1`,
  `ieee/mzero4`, `ieee/cdivchk{d,f,ld}`) — libm and libc are merged; these reasons are stale.
- `pr92904` (objects aligned ≥ 32: not implemented) — a real missing feature, not a GNU extension.
- `20021127-1` (own `llabs`), `20010122-1`, `eeprof-1`, 5 × "includes a file from gcc.dg", 6 × overflow builtins on
  64-bit/mixed types — check each.

## Not reviewed yet (everything else)
optval, optslot, optssa, optloop, optinline, opt64, optcfg, optbase, optfold, legal, isel, regalloc, post, emit, the
front end, the driver; differential generators; ABI interop; front-end fuzzing under ASan/UBSan; determinism.
