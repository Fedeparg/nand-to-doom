# Review: preprocessor, assembler, linker, archiver, libc

Independent adversarial review. Judges: `gcc -E`, GNU as/ld, glibc. Severity:
**high** = memory error or silently wrong output, **medium** = valid input
refused or wrong result in a plausible case, **low** = corner case.

## Findings, fixed (with a regression test unless it says otherwise)

| Component | Severity | Finding | Test |
|---|---|---|---|
| ncpp | high | `, ## __VA_ARGS__ ## x` dropped the comma, then pasted onto the token before the start of the output (ASan: read out of bounds) | `cc/cpp/tests/cases/err_va_comma_paste.c` |
| ncpp | medium | the arguments after `, ##` were expanded on their own before insertion: `A(A())` gave `,,` | `cases/va_comma.c` |
| ncpp | medium | a macro name that must not be expanded again lost that mark when pasted with an empty argument: `#define AB AB/` came out as `AB/ /` | `cases/paint_paste.c` |
| ncpp | low | white space around arguments and macros that expand to nothing was lost or moved, visible through `#` | `cases/spacing.c`, generator `random-space` |
| nld, nas | high | `%pcrel_lo(label+4)`: nld ignored the addend and loaded the wrong word, silently. GCC writes this for 64-bit accesses with `-mcmodel=medany -mexplicit-relocs`; by default it writes `lla`, so our builds were not affected | `cc/ld/tests/check.sh`, `cc/as/tests/check.sh` |
| nld | medium | `%pcrel_lo` of a global label was refused | `cc/ld/tests/check.sh` |
| nld | high | relocations at one address were sorted by type, not kept in file order: SET8 + SUB8 gave 9 where GNU ld gives 5 | same |
| nld | medium | commons or sections that wrap past 4 GiB linked without a diagnostic | same |
| nas | medium | `.equ` values were cut to 32 bits: `li t0, B>>12` with `B = 0x80000000` was refused | `cc/as/tests/check.sh` |
| nas | medium | comparisons had the precedence of `+`: `3 == 1 + 2` gave 2 | same |
| nas | medium | a symbol redefined with `.set` never converged ("layout did not converge") | same |
| nar | low | did not compile with our own strict flags on rv32 GCC (`-Wmaybe-uninitialized`) | no test |
| libc | medium | `fdopen(fd, "a")` did not append | `libc/tests/host/test_stdio.c` |
| libc | medium | after any earlier error on a stream, `fprintf` returned -1 although it wrote, `fread` returned 0 with data left and `fgets` lost the last line | same |
| libc | low | `scanf` of numbers over 1099 characters lost digits and exponent | `libc/tests/host/test_scanf.c` |
| libc | low | `scanf("%lf")` stopped inside `nan(...)`; `%p` did not read back the `(nil)` that `printf` writes | same |
| libc | low | `mktime`/`strftime` overflowed a 32-bit `long` for years near `INT_MAX` | `libc/tests/qemu/date.c` |
| libc | low | `%.*a` with a precision near `INT_MAX` overflowed an `int` | no test, found by reading |

## Judged: the two changed tests in `net/`

- Connecting to 127.0.0.1 gives its result on the first call: **not weaker**.
  The test now also demands `ECONNREFUSED` and `EISCONN`.
- One retry after a half-open handshake: justified (at 20 % loss, seven
  exchanges in a row fail about once in 1300), but **slightly weaker**: nothing
  limited how often it happened. The random mode now fails if more than
  2 + 0.5 % of the scenarios need it.

## Open, not fixed

- `%.*f`, `%.*a` with a precision above `INT_MAX - 1100` are clamped and return
  a smaller count; glibc returns -1.
- `system()` does not ignore SIGINT and SIGQUIT in the parent (POSIX).
- `%ls` and `%lc` are not supported.
- nas refuses `.set alias, extern_symbol`; GNU as accepts it.
- A common symbol does not pull the archive member that defines it; GNU ld does.
- `gmtime` gives up about 10 % before `tm_year` is full.
- ncpp: no universal character names in identifiers; `#pragma once` goes by path.

## Found sound

- `fs/cache.c` and the journal, by reading: only unpinned buffers can be
  evicted, and dirty data reaches the disk before the transaction that points to
  it; the header of an emptied log is flushed before the log is overwritten; a
  mount skips a sequence number, so a torn transaction can never be completed by
  a later one; freed blocks wait for commit, and for the checkpoint while they
  have an image in the log. Block arithmetic: 2^24 blocks are 2^27 sectors, file
  offsets are 64 bits wide until they are block numbers.
- Buffer references: at the end of every API call no buffer is still referenced,
  every buffer is either in the LRU list or pinned by the transaction, and the
  dirty, pending and quarantine counts agree (150 000 checks in an instrumented copy: 300
  fuzzed images, 12 000 differential operations, the unit tests with 70 injected I/O
  errors, 130 crash points).
- Range limits of branches and JAL, inside and across sections, equal to GNU.
- `scanf` of `0x` and `1e+` fails in ours and not in glibc: C99 is on our side.
- Update streams (seek, ungetc, switching direction) equal to glibc in the random sessions.
- ncpp, nas, nld and nar built for rv32 with our strict flags and our libc, run
  under qemu-user, give the same bytes as the host builds (130 outputs).
- 6000 mutated objects and archives through nld, nar and ndis with ASan/UBSan: no crash.
- By reading only: `libc/rt`, malloc, qsort, setjmp, crt0 alignment, syscall stubs,
  strtod, exit order.

## How it was checked

`make check` in `cc/cpp`, `cc/as`, `cc/ld`, `cc/ar`, `net` and `fs`; `make -C libc host-check
qemu-test kernel-test`; `cc/as/tests/encoding.sh` and `cc/ld/tests/interop.sh` in the image.
The last ncpp commit (which comma `, ##` looks at, and white space after nested empty
expansions) was compared with GCC only on the directed cases and on the two random
programs that showed it: `make -C cc/cpp check` is still to be run on it.
Not run: the new limit in the `net` random mode beyond 100 scenarios, the long `make test` variants, `cc/as/tests/selfhost.sh`, very large inputs
(over 65535 sections, objects over 2 GiB), an n2fs volume near 64 GiB.
