# nand-to-doom

A whole computer from scratch, from the logic gate to Doom, running in a browser tab: our own hardware
description language, RISC-V chip, emulator, C compiler, assembler, linker, C library, operating system and
desktop, and on top of them the game.

All of it was written by AI agents (Claude), coordinated by an orchestrator and working from one person's brief: [`docs/BRIEF.md`](docs/BRIEF.md).

**Try it: <https://nand-to-doom.pages.dev>** (about 21 MB to load; nothing is installed and nothing leaves the tab).

![A tour of the demo page: the introduction, a C program compiled and run, the desktop, a story by the language model, Doom](docs/img/tour.gif)

*Twenty-two seconds of the demo page, at its real speed; what is cut is the time between scenes (`tests/e2e/tour`).*

Doom (third party, like its data) is compiled by our compiler, linked with our C library, and runs on our kernel.
The page runs it on our emulator; the chip is a circuit that we simulate, far too slowly to play on. Programs
run on both in lock-step, and every instruction retired must be the same. One is never passed off as the other.

## Run it

```sh
git clone https://github.com/Fedeparg/nand-to-doom && cd nand-to-doom
tools/third_party/fetch doomgeneric freedoom    # the game and its data, 63 MB; without them the demo has no Doom
make demo                                       # builds everything and serves http://localhost:8000/
```

Open the page and type `doom`. `make demo PORT=9000` takes another port; Ctrl-C ends the server, which listens on
127.0.0.1 only. `make demo-native` runs the same system in the terminal, without pictures (Ctrl-A x quits).

**Needed:** Linux on x86-64 (nothing else has been tried) with Rust through `rustup`, `gcc` and the static libc, `make`,
`patch`, `git`, Python 3, `flock`, `curl` and `unzip`. `rustup` downloads by itself the version and the WebAssembly
target that [`rust-toolchain.toml`](rust-toolchain.toml) names (700 MB on disk). It must be a git clone: the image
carries the sources that git lists. No Docker and no RISC-V compiler: everything that runs on the machine is built by the
compiler in [`cc/`](cc/). From a clean clone the build took 42 s on two CPUs of the
development machine, that download included, and left about 200 MB in `build/` and `target/`.

### In the page

| Type | |
|---|---|
| `doom` | click the screen to give it keyboard and mouse; Alt+Enter or the button under the screen for full screen; Esc releases the mouse and opens the game's menu ([keys](ports/doom/README.md)) |
| `desktop &` | windows: terminal, editor, file manager, web browser, stories by the language model, Doom from the menu; `wmctl quit` ends it |
| `llm` | a small language model: type how a story begins; Ctrl-D ends it. On the desktop, Stories in the menu |
| `ncc hello.c -o hello && ./hello` | compiles a small C program with our compiler, there in the tab, and runs it |
| `ls /bin`, `help` | all the programs; the introduction again |

The characters are those of your own keyboard layout, on the console and on the desktop: `ñ`, `ç`, accents typed with
two keys, the symbols behind AltGr. Games go by the position of the keys. The canvas grows with the window, in whole
multiples of the machine's pixels where that wastes little room.

`make serve` serves it again without building. Next to the demo, at `about.html`, is **How it is made**: the way up from the NAND gate
to Doom, a layer at a time, with diagrams ([`web/about.html`](web/about.html)).

| | |
|---|---|
| ![The console at boot](docs/img/shell.png) | ![The desktop](docs/img/desktop-browser.png) |
| The console, as it greets you | The desktop: terminal, files, editor |
| ![The web browser of the desktop](docs/img/browser-page.png) | ![The language model](docs/img/llm.png) |
| The desktop's web browser; in the page it reaches only the machine's own small site | `/bin/llm`, a model of 2.28 M parameters |

All are screenshots of the demo page in headless Chrome: `tests/e2e/pictures`. Those of `web/` come from `tests/e2e/social`, and
[Doom in the page](docs/img/doom-browser.png) from `tests/e2e/doom --picture OUT.png`. Also the browser [with a network](docs/img/browser.png) in the native emulator, from an earlier build.

![The simulated chip, all 103,564 NAND gates, drawing a frame of Doom in its RAM](docs/img/doom-circuit.gates.gif)

The chip itself, as a netlist of NAND gates simulated at about 8,000 cycles per second, drawing the first frame of the game over the title
picture: what is shown is Doom's own drawing buffer in the circuit's RAM, sampled every 40,000 cycles. The boot up to there ran on the fast
simulator of the same netlist. The same on the [framebuffer, on the fast simulator](docs/img/doom-circuit.gif), and a
[still](docs/img/doom-circuit.png); how they are made: [`rtl/README.md`](rtl/README.md).

### Putting it on a web site

```sh
make site                                  # after `make image`: build/site/, all that has to be uploaded; it uploads nothing
make site SITE_URL=https://example.org     # the same, with the absolute address that pictures for links need
```

`build/site/` is self-contained (about 22 MB): the page, the emulator, the ROM, `about.html`, `og.png` (the picture for links) and
the disk as `disk.img.gz`, which the page decompresses itself, so no file is larger than the 25 MiB some hosts allow. Any static
server that sends `.wasm` as `application/wasm` and uses HTTPS will do. A disk image with Doom contains GPL code: read the
`README.txt` that comes in the directory and [`ports/doom/README.md`](ports/doom/README.md) before giving it to others.

## Architecture

```
 Doom (third party + our adaptation layer)                       ports/doom/
 Language model: integer inference, own tokenizer                user/llm/
 Desktop: window server, terminal, editor, files, browser, ...   desktop/
 Shell, make, over fifty utilities                               user/
 C library, maths library, soft-float runtime                    libc/
 Kernel: processes, virtual memory, files, sockets, tty          kernel/, rom/ (boot)
 Journaled file system · TCP/IP with IPv4 reassembly             fs/ · net/
 C compiler, preprocessor, assembler, linker, archiver           cc/          builds all of the above, also from inside
 =============== RV32IMA, M/S/U modes, Sv32, our devices: docs/contracts/MACHINE.md ===============
 the machine, twice:
   fast emulator, native and WebAssembly    crates/emu    what you play on
   chip, written in our HDL                 rtl/          compared with the emulator, instruction by instruction
     HDL: elaboration to gates, two simulators, SAT prover       crates/hdl
       NAND gates, D flip-flops, memory macros
```

- **Chip**: 103,564 two-input NAND gates and 6,132 flip-flops, plus memory macros for RAM, ROM, the buffers of the devices and a TLB of
  64 + 64 entries (`make -C rtl stats`). `nhdl equiv` proves with a SAT solver that the gate netlist of every
  module and the program that the fast simulator runs are the same function, for every state and input. What says
  that the chip is *right* is another thing: riscv-tests, riscv-arch-test, random programs and our own kernel run on it,
  most of them with every retired instruction compared with the emulator's. More in [`rtl/README.md`](rtl/README.md).
- **Compiler**: `ncc`, C99 with an optimiser; `-O2` is what builds the system. `make TOOLCHAIN=gnu` builds the same system with RISC-V GCC,
  as a reference. How the two compare in speed: [`cc/docs/PERF.md`](cc/docs/PERF.md).
- **Self-hosting**: inside the running system, `make world` in `/usr/src` rebuilds the toolchain, the libraries, the kernel, the boot ROM, the
  programs and the desktop, and Doom if its sources are there (the demo image does not carry them). The result is a fixed point: 162 files, byte for byte the same whether built on the host
  (generation 0), by the system itself (1), or by the system that this produced (2): `tests/selfhost/run`, [`docs/SELFHOST.md`](docs/SELFHOST.md).
- **File system**: n2fs, with a journal; its tests cut the power at every kind of moment and check what is left.
  [`docs/contracts/FS.md`](docs/contracts/FS.md).
- **Language model**: int8 weights, integer arithmetic only, trained by us on a GPU with PyTorch as a tool. It writes children's stories,
  grammatical and not always coherent. The trained weights are in the repository, [`user/llm/weights/stories.f16`](user/llm/weights/) (4.6 MB,
  with their provenance), and so are the tokenizer, the trainers and the inference: [`docs/LLM.md`](docs/LLM.md).

```
 browser tab                                     files next to the page
 +------------------------------------------+
 | web/: console, canvas, input, audio      |<-- n2d_emu.wasm (crates/emu)
 |            C ABI (docs/contracts/WASM.md)|<-- rom.bin      (rom/)
 |   emulator:  ROM -> disk -> kernel -> sh |<-- disk.img     (boot header + kernel +
 +------------------------------------------+                  n2fs root file system)
```

`make skeleton` takes one `hello.c` through all of it: our compiler, C library and kernel, then the native emulator, the
page in Chrome, the circuit in lock-step with the emulator, and the start of the boot on the NAND netlist.

## Tests

**[`docs/SUITES.md`](docs/SUITES.md)** is the table of results: every suite, external and our own, with what passed, what failed, what is
excluded and why, and the command that repeats it. It is generated from recorded runs; a result whose
inputs have changed since is shown as stale, without numbers. The external judges are riscv-tests, riscv-arch-test against the Sail model, QEMU,
gcc.c-torture, c-testsuite, Csmith against GCC, the Linux TCP/IP stack, and Doom itself built for x86-64.

```sh
tools/setup                    # once: the Docker image with the judges, 1.4 GB
tools/third_party/fetch        # once: the external suites, 100 MB (needs xz too)
make check                     # fast tests of every layer; what a change must pass
tests/suites/run --list        # the suites; tests/suites/run SUITE runs one, tests/suites/report rewrites the table
make image && tests/e2e/run    # use the demo page in headless Chrome: console, disk, input
tests/e2e/desktop              # the desktop in the page
make -C ports/doom all && tests/e2e/doom    # play Doom in the page: the picture against the x86-64 build, pixel by pixel
```

They need Docker, usable without sudo, for QEMU, RISC-V GCC and Csmith; Google Chrome, as `google-chrome`; and `dash`. What is missing
is reported by `tools/setup`. One layer: `make -C DIR check` (quick) or `test` (long), for `cc`, `libc`, `rom`, `kernel`, `fs`, `net`,
`user`, `user/llm`, `desktop`, `ports/doom`, `rtl` and `web`.

Other documents write `tools/heavy timeout N` before such commands. That is a queue for the shared development
machine, with limits of memory and CPU: elsewhere, leave it out.

## Limits

**The machine**
- The chip is a circuit that we simulate; nobody has synthesised it or put it on an FPGA. Its longest path is over 700 gates, and it runs with RAM that
  answers at once; the caches for slower RAM exist, and only tests use them. One core, one instruction at a time; no FPU, no compressed instructions, no PMP.
- The simulation runs at about 1 MHz. The kernel's tests and Doom have run on the circuit; the desktop and the self-hosting have not.
- riscv-arch-test has no tests of Zicsr or Sv32 for 32 bits: those rest on riscv-tests, our kernel and comparisons with QEMU.

**The page**
- Its network ends inside the tab: the emulator's own gateway gives the machine an address, names and one small web site (`http://www.n2d/`),
  which the desktop's browser can open. Nothing of the Internet can be reached. The native emulator with `--net-lan` reaches other computers. HTTP only, no HTTPS.
- Tested in headless Chrome, and by a person in one ordinary browser (Doom with sound, the desktop). Firefox and Safari have not been tried.
- Keyboard layouts were tested with simulated events, not with physical keyboards (AltGr, Option on a Mac, input methods).
- The disk is kept in the browser between visits ("Factory disk" forgets it); what was written in the last seconds before closing the tab, without `sync`, can be lost. The console is not a VT100: it knows cursor left/right, erase and reset, and ignores colours.
- The machine runs at 100 million instructions per second; as WebAssembly the emulator reaches about 270 million on the
  development machine while it is busy (`web/test/run --bench`; [`STATUS.md`](STATUS.md) has 330 from an earlier run). On a slower one the guest runs slower than real time; the page shows the ratio.

**The software**
- The host's GCC builds our compiler the first time, and Rust builds the emulator and the HDL tools, which are not part of the self-hosting; nor is `/bin/llm`.
- Compiler: three reviews found silent miscompilations at `-O1` and `-O2` that c-torture and Csmith had missed. They are fixed; there may be more.
  Known and open: a packed bit-field over nine bytes is refused, overlapping `case` ranges are accepted, complex division is imprecise near the
  ends of the range, `setjmp` is recognised only by its name, very deep nests of loops compile slowly, stores that nobody reads to arrays inside a block are not
  removed. `long double` has 64 bits. No inline assembly. [`docs/reviews/compiler.md`](docs/reviews/compiler.md).
- Kernel: the review of its isolation found no way to reach memory that is not one's own, and left suspicions that nobody has proven: a `fork` that takes
  memory promised to others, and long `mmap` calls that cannot be interrupted. The fuzzer of system calls timed out once and it could not be repeated. Under QEMU
  the kernel's tests of disk, screen and sound return at once and count as passed; only our emulator and the circuit have those devices.
  [`docs/reviews/kernel-isolation.md`](docs/reviews/kernel-isolation.md).
- One test of the file system under power cuts (`test_crash`) failed once and never again in 36 repetitions; the cause is unknown. `fsck` finds
  damage but repairs little. [`docs/reviews/fs-net-userland.md`](docs/reviews/fs-net-userland.md).
- One user, no permissions between programs: any of them can read the screen's description and the clipboard. Network: no IPv6, no window scaling, no SACK; one
  source can starve the reassembly of the others. Shell: no `umask`, `getopts`, `readonly`; there is no `expr`.
- The reviews in [`docs/reviews/`](docs/reviews/) were made by AI agents other than the ones that wrote the code, not by people; each says what it left open. The
  design of the chip, the Doom port, the language model and the page have had no such review.

## Documents

[`STATUS.md`](STATUS.md), a working log: what works and the command that proves it, known problems ·
[`DECISIONS.md`](DECISIONS.md), why things are as they are · [`docs/contracts/`](docs/contracts/), the interfaces between layers ·
[`docs/hdl/LANGUAGE.md`](docs/hdl/LANGUAGE.md), the HDL · [`cc/docs/`](cc/docs/), the compiler · [`docs/INFRA.md`](docs/INFRA.md), versions and tools ·
[`docs/BRIEF.md`](docs/BRIEF.md), the commission, in Spanish.

## Licence

Our own code is under the MIT licence ([`LICENSE`](LICENSE)): do what you like with it. The exception is [`ports/doom/`](ports/doom/), our
adaptation of Doom: it patches and links with doomgeneric, so it is under the GPL, version 2 or later ([`ports/doom/COPYING`](ports/doom/COPYING)),
and so is any disk image that carries the game. Third-party parts keep their own licences and are downloaded, never committed:
[`docs/THIRD_PARTY.md`](docs/THIRD_PARTY.md).
