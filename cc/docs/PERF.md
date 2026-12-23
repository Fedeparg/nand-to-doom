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
| M instructions | gcc-O0 | gcc-O2 | ncc-O0 | ncc-O1 | ncc-O2 | ncc-O0 / GCC -O2 | ncc-O1 / GCC -O2 | ncc-O2 / GCC -O2 |
|---|---|---|---|---|---|---|---|---|
| interp | 9.73 | 5.03 | 8.27 | 5.79 | 5.43 | 1.64 | 1.15 | 1.08 |
| ints | 9.77 | 3.74 | 8.45 | 3.76 | 3.29 | 2.26 | 1.00 | 0.88 |
| pointers | 10.25 | 3.80 | 9.32 | 4.49 | 3.81 | 2.45 | 1.18 | 1.00 |
| render | 16.17 | 6.36 | 14.36 | 7.84 | 7.08 | 2.26 | 1.23 | 1.11 |
| softfp | 31.70 | 7.44 | 26.70 | 16.36 | 7.86 | 3.59 | 2.20 | 1.06 |
| sort | 9.01 | 3.19 | 8.56 | 3.89 | 3.71 | 2.69 | 1.22 | 1.16 |
| strings | 2.65 | 0.94 | 2.24 | 1.17 | 0.95 | 2.38 | 1.25 | 1.01 |
| wide | 3.86 | 1.02 | 4.33 | 2.68 | 0.94 | 4.23 | 2.62 | 0.92 |
| ncc1 | 60.17 | 26.13 | 52.59 | 32.31 | 28.02 | 2.01 | 1.24 | 1.07 |
| **geometric mean** |  |  |  |  |  | **2.51** | **1.38** | **1.03** |
<!-- end -->

## Code size

<!-- size -->
| code bytes | gcc-O0 | gcc-O2 | ncc-O0 | ncc-O1 | ncc-O2 | ncc-O0 / GCC -O2 | ncc-O1 / GCC -O2 | ncc-O2 / GCC -O2 |
|---|---|---|---|---|---|---|---|---|
| interp | 2748 | 1516 | 2052 | 1232 | 1232 | 1.35 | 0.81 | 0.81 |
| ints | 1868 | 1036 | 1532 | 996 | 908 | 1.48 | 0.96 | 0.88 |
| pointers | 1616 | 2316 | 1404 | 988 | 1008 | 0.61 | 0.43 | 0.44 |
| render | 2728 | 1788 | 2196 | 1516 | 1556 | 1.23 | 0.85 | 0.87 |
| softfp | 2184 | 1528 | 1584 | 1384 | 1236 | 1.04 | 0.91 | 0.81 |
| sort | 2872 | 1632 | 2608 | 1888 | 1948 | 1.60 | 1.16 | 1.19 |
| strings | 1924 | 1024 | 1600 | 1268 | 988 | 1.56 | 1.24 | 0.96 |
| wide | 3104 | 1360 | 2244 | 1544 | 1124 | 1.65 | 1.14 | 0.83 |
| ncc1 | 216508 | 176964 | 191004 | 165012 | 186700 | 1.08 | 0.93 | 1.06 |
| **geometric mean** |  |  |  |  |  | **1.24** | **0.90** | **0.84** |
<!-- end -->

## Doom

<!-- doom -->
| Doom, demo3 | M instructions | M per frame | code KiB | / GCC -O2 |
|---|---|---|---|---|
| gcc-O2 | 10479 | 1.73 | 345 | 1.00 |
| ncc-O0 | 19105 | 3.16 | 418 | 1.82 |
| ncc-O1 | 10960 | 1.81 | 328 | 1.05 |
| ncc-O2 | 10098 | 1.67 | 342 | 0.96 |
<!-- end -->

## What compiling costs

`ncc1` compiled by itself at -O2 with our libc, compiling all of its own source (29 files, 18 300 lines; 35 600 after
preprocessing), in instructions of our machine. Preprocessing, assembling and linking are not included.

| Level | M instructions | per line after preprocessing | / -O0 | seconds at 100 MIPS |
|---|---|---|---|---|
| -O0 | 362 | 10 200 | 1.00 | 3.6 |
| -O1 | 529 | 14 900 | 1.46 | 5.3 |
| -O2 | 965 | 27 100 | 2.67 | 9.7 |

`cc/tests/profile.c` shows where the instructions of any user program go; with `-i NAME,NAME` it gives the cost of
functions with all they call, which for the passes of the compiler is the table one wants. What helped, in order:
not repeating analyses and passes when nothing changed since, printing each function once, less code from inlining
(it is compiled too), and clearing memory eight words at a time.

## Tried and left out

- Shrink-wrapping (the frame set up only behind the early returns): 194 functions of the compiler and Doom, -0.1% on Doom
  and -0.5% on `ncc1`, for 300 lines after register allocation.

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
