# nand-to-doom

A whole computer from scratch, from the logic gate to Doom, running in a browser tab: own hardware
description language, RISC-V chip, emulator, C toolchain, operating system, desktop, and finally Doom
on top of all of it.

**Today** the page boots our own kernel, from our own boot ROM, on our own emulator compiled to
WebAssembly, to an interactive shell. From there Doom plays, and
`desktop &` starts the desktop.

![The kernel's shell running in the browser tab](docs/img/shell.png)

The commission (in Spanish): [`docs/BRIEF.md`](docs/BRIEF.md). Interfaces between layers:
[`docs/contracts/`](docs/contracts/).

## Status

What works, what is in progress and the command that proves each claim: [`STATUS.md`](STATUS.md).

## Layers

```
 Doom (third-party code + our adaptation layer)       ports/doom/     works
 Desktop: windows, terminal, editor, browser          desktop/        works on the native emulator
 User programs, shell                                 user/           works
 C library, runtime                                   libc/           works
 Kernel: processes, virtual memory, VFS, tty          kernel/, rom/   works
 File system (journaled), network stack               fs/, net/       works
 C compiler, preprocessor, assembler, linker          cc/             works
 ------------------------------ RV32IMA + Sv32 + devices (docs/contracts/MACHINE.md) -----------
 Fast emulator, native and WebAssembly                crates/emu      works   <- what you play on
 Chip, written in our HDL                             rtl/            works, about 1 MHz simulated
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

Needed on the host: Rust with the `wasm32-unknown-unknown` target, gcc (with the static libc), Python 3,
make; Google Chrome for the browser tests. Everything that runs on the machine is compiled by our own
compiler. Docker holds only the judges (QEMU, RISC-V GCC): some tests need it, and so does
`make TOOLCHAIN=gnu`, the same system built by GCC. See [`docs/INFRA.md`](docs/INFRA.md).

```sh
tools/setup                 # once: wasm target, and the image with the judges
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

The machine starts on the console. `desktop &` starts the desktop on the screen; `wmctl quit` ends it.
After `touch /etc/start-desktop` it starts by itself at every boot (in the page the disk is forgotten on
reload, so there it lasts until then). The desktop is tested on the native emulator, not yet in a browser.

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

- The desktop and the network have not been tested in the browser yet.
- The chip and the HDL are not on this path: the demo runs on the emulator only.
- Our compiler builds everything that runs on the machine. The host gcc builds the compiler itself and the
  other tools that run on the host, and GCC, binutils and QEMU judge ours in the tests.
- The console pane is a line-oriented terminal, not a VT100: no cursor addressing, colours ignored.
- Disk writes in the browser are kept in memory and lost on reload.
- The emulator runs at about 330 MIPS as WebAssembly on the development machine; a slower host simply
  runs the guest slower than real time. The page shows the ratio.
- The browser test runs in headless Chrome only. Other browsers have not been tried.
