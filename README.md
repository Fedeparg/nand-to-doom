# nand-to-doom

A whole computer from scratch, from the logic gate to Doom, running in a browser tab: own hardware
description language, RISC-V chip, emulator, C toolchain, operating system, desktop, and finally Doom
on top of all of it.

**Today** the page boots our own kernel, from our own boot ROM, on our own emulator compiled to
WebAssembly, to an interactive shell. Doom does not run yet.

![The kernel's shell running in the browser tab](docs/img/shell.png)

The commission (in Spanish): [`docs/BRIEF.md`](docs/BRIEF.md). Interfaces between layers:
[`docs/contracts/`](docs/contracts/).

## Status

What works, what is in progress and the command that proves each claim: [`STATUS.md`](STATUS.md).

## Layers

```
 Doom (third-party code + our adaptation layer)                       planned
 Desktop: windows, terminal, editor, browser          desktop/        planned
 User programs, shell                                 user/           throw-away set (user/mini)
 C library, runtime                                   libc/           works (libm in progress)
 Kernel: processes, virtual memory, VFS, tty          kernel/, rom/   works
 File system (journaled), network stack               fs/, net/       fs works, net in progress
 C compiler, preprocessor, assembler, linker          cc/             compiler in progress, rest works
 ------------------------------ RV32IMA + Sv32 + devices (docs/contracts/MACHINE.md) -----------
 Fast emulator, native and WebAssembly                crates/emu      works   <- what you play on
 Chip, written in our HDL                             rtl/            in progress
 HDL: elaboration to gates, simulators                crates/hdl      works
 NAND gates
```

The circuit and the emulator implement the same machine. The circuit is far too slow to play on: you
play on the emulator, and the two are to be shown equivalent by comparing their execution traces. One
is never passed off as the other.

```
 browser tab                                     files next to the page
 +------------------------------------------+
 | web/: console pane, canvas, input, audio |<-- n2d_emu.wasm (crates/emu)
 |            C ABI (docs/contracts/WASM.md)|<-- rom.bin      (rom/)
 |   emulator:  ROM -> disk -> kernel -> sh |<-- disk.img     (boot header + kernel ELF +
 +------------------------------------------+                  n2fs root file system)
```

## Run the demo

Needed on the host: Rust with the `wasm32-unknown-unknown` target, Docker (RISC-V GCC lives in a
pinned image), Python 3, make; Google Chrome for the browser tests. See
[`docs/INFRA.md`](docs/INFRA.md).

```sh
tools/setup                 # once: toolchain image and wasm target
make demo                   # build build/demo/ and serve it on http://localhost:8000/
make demo PORT=9000
make demo-native            # the same system in this terminal; Ctrl-A x quits
```

`build/demo/` is self-contained: any static server that serves `.wasm` as `application/wasm` will do.
The page boots `rom.bin` + `disk.img` by default; `?kernel=URL` or `?rom=URL&disk=URL` select something
else (`ram`, `timebase`, `deterministic=1` are also read).

`make image` includes Doom when its source and data have been fetched
(`tools/third_party/fetch doomgeneric freedoom`): type `doom`, then click the screen to play. See
[`ports/doom/README.md`](ports/doom/README.md).

![Doom in the page](docs/img/doom-browser.png)

In the page, click the console to type into the serial port. Try `ls /bin`, `cat /etc/motd`,
`echo hi | cat`. The screen appears when a program presents a frame (`ktest fb` does); click it to
give it the keyboard and capture the mouse (`intest` prints the events, Escape ends it).

On a shared development machine builds take a lock, applied by the caller. Never run the server under
it: it would keep the lock for as long as it runs.

```sh
tools/heavy timeout 900 make image     # heavy: build
make serve                             # light: serve build/demo
```

## Tests

**Results of every suite** (external and own: passed, failed, excluded with the reason, and the
command that reproduces each) are in the generated table [`docs/SUITES.md`](docs/SUITES.md).
`tests/suites/run --list` shows the suites, `tools/heavy timeout N tests/suites/run SUITE` runs one
and `tests/suites/report` regenerates the table.

The external suites need their sources once: `tools/third_party/fetch`.

```sh
tools/heavy timeout 900 make check                      # merge gate (fast tests of every layer)
tools/heavy timeout 900 make image                      # build the demo, then
tools/heavy timeout 300 tests/e2e/run                   # drive it in headless Chrome
tools/heavy timeout 300 make -C web test                # page tests with a bare-metal guest
tools/heavy timeout 1500 make -C tests test             # image, e2e, riscv-tests, kernel tests
```

The browser test boots the image, types commands with real key events, checks their output, mouse
capture, pause, reset and the error panel, and leaves screenshots in `build/e2e/`.

## Honest limits

- No Doom, no desktop, no network in the browser yet.
- The chip and the HDL are not on this path: the demo runs on the emulator only.
- Kernel, ROM and user programs are still compiled with GNU gcc, as and ld (bootstrap crutch); our
  compiler does not build them yet.
- The user programs are a throw-away set (`user/mini`) with a minimal shell: no history, no
  completion, no cursor movement inside a line.
- The console pane is a line-oriented terminal, not a VT100: no cursor addressing, colours ignored.
- Disk writes in the browser are kept in memory and lost on reload.
- The emulator runs at about 330 MIPS as WebAssembly on the development machine; a slower host simply
  runs the guest slower than real time. The page shows the ratio.
- The browser test runs in headless Chrome only. Other browsers have not been tried.
