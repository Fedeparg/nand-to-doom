# ncc1 and ncc: what they accept and how they are tested

`ncc1` compiles preprocessed C to assembly for RV32IMA, ILP32, soft float. `ncc` is the driver.
The IR and the pass interface are in [IR.md](IR.md).

## Usage

    ncc1 [-O0|-O1|-O2] [-w] [-o out.s] in.i     errors: file:line: error: ...; exit code 1
         -dump-ir[=2]   print the IR after the passes (=2: also after legalisation)
         -verify-ir     check the IR after every stage (the test runners always do)
         -regs=N        allocate from N registers only (spill stress test)

    ncc [-E|-S|-c] [-o file] [-I dir] [-isystem dir] [-include file] [-D m[=v]] [-U m] [-nostdinc]
        [-nostdlib] [-O0..2] [-l lib] [-L dir] [-Ttext=addr] [-w] [-v] files.{c,i,s,o,a}

`ncc` runs each stage with our tool if it sits next to `ncc` in `build/host/bin` (`ncpp`, `ncc1`, `nas`,
`nld`), otherwise with the GNU one. `NCC_TOOLCHAIN=gnu|n2d` forces all stages, `NCC_CPP`, `NCC_AS`, `NCC_LD`
(`gnu`, `n2d` or a path) one of them. `NCC_DK` is the `tools/dk` to use (`none` inside the container).
`NCC_SYSROOT` defaults to `build/target-n2d` (`include/`, `lib/{crt0.o,libc.a,librt.a}`), or `/usr` when installed in `/bin`.

## Language

All of C99, except that the `_Imaginary` types do not exist (they are optional). This includes VLAs and variably modified types, compound literals, designated
initialisers, flexible array members, wide strings, UCNs, hexadecimal floats, K&R definitions. C11 additions:
`_Static_assert`, `_Generic`, `_Noreturn`, `_Alignas`, `_Alignof`, anonymous structs and unions.

`_Complex` multiplication uses the plain formula (as with `CX_LIMITED_RANGE`): infinities are not recovered as in
Annex G. Division is scaled against overflow.

Implementation-defined choices, equal to the RISC-V GCC with `-funsigned-char` unless noted:
`char` is unsigned; plain bit-fields are signed unless of type `char`; bit-fields may have any integer type,
fill units from the least significant bit and do not cross a unit of their type; values of bit-fields wider than
`int` keep their exact width in arithmetic; an enum is `unsigned int` unless it has negative constants; `>>` of
negative values is arithmetic; `wchar_t` is `int`. **`long double` is 64 bits** (contract; the psABI says 128).

A floating value converted to an integer type narrower than `int` goes through `int`, for constants too; out of range
(undefined in C) GCC does the same at run time but saturates constants to the narrow type.
Variables that are arrays or records of at least 4 bytes are word-aligned (as with GCC); string literals are not.

GNU extensions accepted, because external code and the test suites use them:

- `__extension__`, `__restrict`, `__inline`, `__volatile__`, `__signed__`, `__alignof__`, `typeof`
- `__attribute__`: `packed`, `aligned`, `noreturn`, `weak`, `alias`, `mode`; others are ignored, except those
  that would change data layout (`vector_size`, `scalar_storage_order`), which are errors
- `#pragma pack` with `()`, `(N)`, `(push)`, `(push, N)`, `(pop)`; other pragmas are ignored
- `asm("name")` on declarations; `asm("" : ... )` with an empty template (moves operands only)
- statement expressions, `a ?: b`, case ranges, zero-length arrays, empty structs and initialisers,
  binary constants, arithmetic on `void *`, implicit function declarations (with a warning)
- `__real__`, `__imag__`, imaginary constants (`1.0i`), `_Complex` integers
- `__builtin_*`: see the table in `cc/ncc1/builtin.c`

Refused with an error: inline assembly, nested functions, labels as values, vector types, `__int128`,
decimal floats, struct members of variable size, automatic objects aligned to more than 16 bytes,
`__builtin_setjmp`, 64-bit `__builtin_*_overflow`.

`inline` without `extern` or `static`: the function is emitted as a local copy when it is used, so a missing
external definition (6.7.4p6) is not noticed.

## Output

Only the directives of SOFTWARE.md section 1, plus `.weak` for the GNU attribute. Addresses are `lui %hi` / `%lo`
pairs (`%lo(sym+off)` may be the offset of a load or store). Conditional branches are always in range: ncc1
measures the function and uses an inverted branch over `j` when the target is far, so the assembler never has to
relax. Runtime calls: the libgcc names in `libc/rt`, and `memcpy`/`memset` for larger copies.

## Optimisation and register allocation

`-O1` is meant for quick builds: values in registers, folding, value numbering, no inlining and no loop
transformations. `-O2` adds those. A function is inlined when its size is below a limit that depends on how often
the call runs and on what all copies of it would take together (`wanted()` in `optinline.c`). How good the code is: [PERF.md](PERF.md). The passes: [IR.md](IR.md).

`regalloc.c` colours the virtual registers of the machine code in order of the cost of not having a register, over
their exact live ranges. Copies are coalesced first. Each range takes the cheapest of: a free register; a
callee-saved one (the first use costs a save); a caller-saved one, stored and reloaded around the calls it lives
across; a stack slot; or, for constants and addresses, computing the value again at each use. At -O2, ranges
that lost are split around the loops where they are used and the colouring is repeated, up to four rounds. `t5` and `t6`
are never allocated: they carry spilled operands. `post.c` then removes redundant moves, threads jumps, drops
unreachable code, duplicates short returns and turns calls before a return into jumps.

## Tests (`cc/tests`)

| Program | Judge | Where |
|---|---|---|
| `run-regress` | transcripts of the RISC-V GCC (`--ref` runs it again); at every level, `opt*.c` are about the optimiser | `check` |
| `run-errors` | expected messages per line; `--fuzz N`: damaged programs must not crash ncc1 | `check` |
| `run-abi N` | random signatures and structs, linked with GCC objects in both directions | `check` |
| `run-selfhost` | ncc1 compiled by itself, under QEMU, gives byte-identical assembly | `check` (quick) |
| `unit/fptest` | constant folding against the host FPU and strtod | `check` |
| `run-c-testsuite` | c-testsuite | `test` |
| `run-c-torture [--part K/N] [--ref]` | gcc.c-torture/execute | `test` |
| `run-kernel [-O0]` | the kernel, compiled by ncc, passes its own QEMU tests | by hand |
| `run-csmith N [SEED]` | same output as GCC on random programs | by hand |
| `bench/run` | same output from every compiler and level; writes PERF.md | by hand |

    tools/heavy timeout 120 make -C cc check          # the merge gate, seconds of work
    tools/heavy timeout 1800 make -C cc/ncc1 test     # or each runner on its own
    NCC1_FLAGS="-O1" cc/tests/run-regress             # any runner with other ncc1 flags

`cc/tests/profile.c` is an emulator that counts instructions per function (or per address) of a user program.

Exclusions, one line each with the reason: `exclude-c-testsuite.txt`, `exclude-c-torture.txt`, `exclude-csmith.txt`.

## Crutches

- The test runners assemble and link with GNU binutils by default, as an independent judge; `NCC_TOOLCHAIN=n2d` uses
  `nas`, `nar` and `nld` (`make check` runs both), and `N2D_EMU=path/n2d-emu` then replaces the container and QEMU.
- `cc/tests/support` is a minimal libc for the tests; `libc/` works too (`ncc` links it by default). The runtime library is already
  ours (`libc/rt`, compiled by ncc1); libgcc is linked only into the reference programs built by GCC.
