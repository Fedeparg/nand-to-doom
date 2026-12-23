# Quality of the code ncc1 generates

Measured with `cc/tests/bench/run --write` (add `--doom` after `make -C ports/doom` and
`cc/tests/bench/build-doom 0 1 2`). The unit is **retired instructions** under `n2d-emu --user`: it is
deterministic, and on our machine every instruction takes one step, loads, multiplications and
divisions included, so it is also the time.

Everything that runs is built by the compiler of the column: the program, the C library it uses and
the runtime library (`libc/rt`). GCC gets the flags Doom is built with. The programs are in
`cc/tests/bench`; `ncc1` is a fixed version of the compiler (commit ba407d6) compiling its own `expr.c`.

## Instructions

<!-- instructions -->
<!-- end -->

## Code size

<!-- size -->
<!-- end -->

## Doom

<!-- doom -->
<!-- end -->

## What compiling costs

`ncc1` compiled by itself at -O2, compiling four of its own files (`expr.c` of ba407d6, `lex.c`, `regalloc.c`,
`optval.c`; 6891 lines after preprocessing), in instructions of our machine:

| Level | M instructions | per line | / -O0 |
|---|---|---|---|
| -O0 | 125.0 | 18 100 | 1.00 |
| -O1 | 201.0 | 29 200 | 1.61 |
| -O2 | 457.7 | 66 400 | 3.66 |

A file of 2000 lines takes 0.7, 1.2 and 2.7 seconds at 50 MIPS. `cc/tests/profile.c` shows where the
instructions of any user program go.

## Before the optimiser

The first version of the compiler, for reference (2.56 times GCC -O2 on average): interp 8.28, ints 8.89,
pointers 9.38, render 14.63, softfp 27.23, sort 8.59, strings 2.25, wide 4.58, ncc1 53.00 M instructions.

## What the cost model implies

- 32-bit division by a constant stays a division: `li` + `div` is two instructions, a multiplication by
  a magic number is three to five. Only what becomes a single instruction is replaced (shifts and masks).
- Multiplication by a constant stays `li` + `mul` for the same reason, unless it is a power of two.
- 64-bit division is a call, so it is narrowed to 32 bits whenever the operands are known to fit.
- A load costs the same as an addition: rematerialising a constant is preferred to reloading it only when it
  takes one instruction.
