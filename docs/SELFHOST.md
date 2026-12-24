# The system rebuilds itself

Inside the running machine, the installed toolchain (`ncc`, itself compiled by `ncc`) rebuilds the whole
system from `/usr/src`; the result is installed and booted, and rebuilds everything again. Fixed point: the two
generations are identical, byte for byte.

## Inside the machine

    cd /usr/src
    make world          # everything, into build/world (OPT=-O1 for less work, OUT= for another directory)
    make install        # replaces the running system: programs, libraries, kernel in the boot sectors
    reboot

`make world` is `mk/world.mk`: one makefile for our `make` and for GNU make. Its components can be asked for one by
one: `headers libs toolchain fs rom kernel userland desktop doom files`. `$(OUT)/root` is a complete root file system,
with the kernel and the ROM in `boot/`. The ROM is not on the disk, so a new `boot/rom.bin` has to be given to the machine
from outside (`n2d-emu --rom`).

The demo image (`make image`) carries the toolchain, the libraries, the image tools, the sources and room for one
`make world`, except the sources of Doom.

The rules that make the output a function of the sources alone:

- The tools that build come from `/bin` (`T=`), the previous generation. Nothing built in a generation runs in it;
  only `install` runs the new `mkdisk`, once everything is built.
- Programs are compiled and linked against the headers and libraries of their own generation.
- Paths are relative (`assert` and the kernel's `KASSERT` record `__FILE__`) and every list of files is sorted.
- Objects and archives hold no times, no user, no path; `__DATE__` is the epoch unless `SOURCE_DATE_EPOCH` is set.

## On the host

    tools/heavy timeout 1500 tests/selfhost/run gen0 hello gen1 gen2 compare
    tests/selfhost/run --list

One stage or several per turn; each leaves its result in `build/selfhost`. The suite table runs the same stages:
`tests/suites/run --full selfhost`.

| Stage | What it does |
|---|---|
| `gen0` | the host-compiled toolchain builds the system with the same `mk/world.mk`, twice: at -O2, generation 0, the reference; at -O1, the seed, which goes to the disk |
| `hello` | boots the seed; inside, compiles and runs `tests/selfhost/hello` at -O0, -O1 and -O2 with our `make` |
| `gen1` | boots the seed; `make world` at -O2 and `make install`; checks that the disk now holds what was built, kernel included |
| `gen2` | boots generation 1, with its own ROM and kernel; `make world` in another output directory |
| `compare` | every file of generations 0, 1 and 2, byte for byte |

A stage refuses the results of an earlier one if the sources have changed since. Each boot has a budget of 120 G
instructions (`BUDGET=`).

Why a seed at another level: with generation 0 on the disk, an installation that did nothing would go
unnoticed, since what it installs is identical. It also shows that the output does not depend on how the compiler
that made it was compiled.

Why the comparison with generation 0 counts: the emulator is deterministic, so a process number that leaked into an
object could be the same in generations 1 and 2. Generation 0 is built by 64-bit programs on another operating
system, with other process numbers, paths, times and directory order.

## Results

Measured at commit 8fd7c90, `n2d-emu --fast`, 128 MiB of RAM, on a shared host:

| | |
|---|---|
| Sources | 663 files in `/usr/src`, 177 of them the Doom game |
| Compiled or assembled | 396 files per generation |
| Produced | 160 files, 7 589 156 bytes: 105 built (85 programs, 4 libraries, kernel, ROM, 14 fonts) and 55 copied (headers, configuration) |
| The seed (-O1) against generation 0 (-O2) | 90 files differ |
| **Generation 1 against 2** | **160 identical, 0 differ** |
| Generation 0 (built on the host) against 1 | 160 identical, 0 differ |
| Making generation 1, with the seed's -O1 tools | 57.4 G instructions, 189 s on the host at 304 MIPS |
| Making generation 2, with generation 1's -O2 tools | 37.3 G instructions, 119 s on the host at 313 MIPS |

Run again at commit f66668e, with one more program: 162 files, 7 701 297 bytes, identical in generations 0, 1 and 2. (The table of
[SUITES.md](SUITES.md) says four more: it also counts the four stages before the comparison.)

So the system rebuilds itself in a little over six minutes of a 100 MHz machine that retires one instruction per cycle. By component, in
seconds of the machine's own clock (100 M instructions each, plus the time asleep). The output is the same -O2 code in both
columns; what differs is how the tools that make it were compiled. The second column was measured at an earlier commit,
with a slower compiler (that build took 42.3 G instructions in all), because generation 2 is now built with a single
command and not timed by component:

| Component | -O1 tools, 8fd7c90 | -O2 tools, 91db8bf | |
|---|---|---|---|
| headers, files | 2 | 1 | |
| libs | 18 | 19 | libc, librt, libm |
| toolchain | 54 | 59 | |
| fs | 10 | 10 | file system and image tools |
| rom | 1 | 1 | |
| kernel | 54 | 54 | with n2fs, n2net and the initrd |
| userland | 34 | 34 | |
| desktop | 329 | 179 | most of it is `mkfont`, drawing the fonts in software floating point: about 147 of the 179 |
| doom | 63 | 60 | |

Some sizes in bytes: `ncc1` 373 836, `kernel.elf` 540 936, `doom` 596 624, `sh` 149 280, `libc.a` 140 906, `rom.bin` 4 140.

The demo image was tried once by hand, at commit da0c937. Its kernel and userland are built by GCC; `make world` inside it
took 35.1 G instructions and gave the same files as generation 0, Doom apart, whose sources it does not carry.

## What is in and what is out

In: the compiler driver, preprocessor, compiler, assembler, linker, archiver, `ndis`, `nnm`; libc, librt, libm, `crt0.o`; the
kernel with n2fs, n2net and the initrd with its test programs; the boot ROM; init, the shell, every utility and `make`;
`mkfs.n2fs`, `fsck.n2fs`, `n2fs-tool`, `mkdisk`, `mkinitrd`, `elf2bin`; the desktop, its programs and its fonts (drawn by `mkfont`).

Doom is built when its sources are present. They are third party, so the repository and the demo image do not carry
them; `tests/selfhost/run` puts the patched copy in `/usr/src/ports/doom/game` if `tools/third_party/fetch doomgeneric` has run.

Out: the language model (`/bin/llm` and its weights, `user/llm`), which `mk/world.mk` does not build yet; the kernel's two test
variants (`kernel-quick.elf`, `kernel-full.elf`: the same kernel with another initrd); the test suites; and everything in Rust, that is, the hardware language, the simulators and the emulator, which run on the host.

## Limits

- The first toolchain has to come from somewhere: generation 0 is built by our sources compiled with the host's GCC. The fixed
  point shows that GCC leaves no trace in the result, not that a compiler was never needed.
- A fixed point is not a proof of correctness: a compiler that miscompiles itself consistently would reach one too.
  The suites in `docs/SUITES.md` are what speaks for correctness.
- The runs use the emulator, not the circuit, which would need days for each generation (37 G instructions at about 1 M cycles per second).
- The desktop and Doom of generations 1 and 2 are compared, not run, by this test. The tests of `tests/desktop` and `tests/doom`
  run builds of the same sources.
- The fonts of generation 0 are drawn with the host's floating point and `libm`, the others with ours. They come out
  identical, but nothing guarantees it for other strokes; generations 1 and 2 do not have that dependence.
- The host's own `mkdisk`, `mkfs.n2fs` and `n2fs-tool` make the first disk and read the results out of the others.
- Replacing the kernel is not atomic: a power cut while `mkdisk -u` writes the boot sectors leaves a disk that does not boot.
