# nand-to-doom

A whole computer from scratch, from the logic gate to Doom, running in a browser tab: own hardware
description language, RISC-V chip, emulator, C toolchain, operating system, desktop, and finally Doom
on top of all of it.

**Today** the page boots our own kernel, from our own boot ROM, on our own emulator compiled to
WebAssembly, to an interactive shell. When Doom's source and data have been fetched, the disk image
contains the game too: type `doom`. `desktop &` starts the desktop.

![The kernel's shell running in the browser tab](docs/img/shell.png)

More pictures: [Doom in the page](docs/img/doom-browser.png), the [desktop](docs/img/desktop-browser.png) there and
[on its own](docs/img/desktop.png), its
[editor](docs/img/editor.png) and [web browser](docs/img/browser.png), and
[Doom on the simulated circuit](docs/img/doom-circuit.png).

The commission (in Spanish): [`docs/BRIEF.md`](docs/BRIEF.md). Interfaces between layers:
[`docs/contracts/`](docs/contracts/).

## Status

What works, what is in progress and the command that proves each claim: [`STATUS.md`](STATUS.md) (a
working log, newest facts not always first). Recorded test results, each with the commit it ran at:
[`docs/SUITES.md`](docs/SUITES.md). Also: [`DECISIONS.md`](DECISIONS.md) (why things are as they are),
[`docs/THIRD_PARTY.md`](docs/THIRD_PARTY.md) (what is downloaded, versions, licences),
[`docs/reviews/`](docs/reviews/) (reviews), [`rtl/README.md`](rtl/README.md) (the chip),
[`docs/hdl/`](docs/hdl/) (the HDL), [`cc/docs/`](cc/docs/) (the compiler),
[`docs/SELFHOST.md`](docs/SELFHOST.md) (the system rebuilding itself), [`docs/LLM.md`](docs/LLM.md) (the small language model).

## Layers

```
 Doom (third-party code + our adaptation layer)       ports/doom/     in the demo image, if fetched
 Desktop: windows, terminal, editor, browser          desktop/        in the demo image; type `desktop &`
 User programs, shell, make                           user/           in the demo image
 C library, maths library, runtime                    libc/           in the demo image
 Kernel: processes, virtual memory, VFS, tty          kernel/, rom/   in the demo image
 File system (journaled), network stack               fs/, net/       fs in the demo; no network in the page
 C compiler, preprocessor, assembler, linker          cc/             builds all that runs on the machine
 ------------------------------ RV32IMA + Sv32 + devices (docs/contracts/MACHINE.md) -----------
 Fast emulator, native and WebAssembly                crates/emu      what you play on
 Chip, written in our HDL                             rtl/            compared with the emulator
 HDL: elaboration to gates, simulators                crates/hdl      simulates the chip
 NAND gates
```

The circuit and the emulator implement the same machine. The circuit is far too slow to play on: you
play on the emulator, and test programs run on both in lock-step, comparing every retired instruction
(the `chip-*` rows of [`docs/SUITES.md`](docs/SUITES.md)). One is never passed off as the other.

```
 browser tab                                     files next to the page
 +------------------------------------------+
 | web/: console pane, canvas, input, audio |<-- n2d_emu.wasm (crates/emu)
 |            C ABI (docs/contracts/WASM.md)|<-- rom.bin      (rom/)
 |   emulator:  ROM -> disk -> kernel -> sh |<-- disk.img     (boot header + kernel ELF +
 +------------------------------------------+                  n2fs root file system)
```

## Run the demo

Needed on the host: Rust through `rustup` (it installs the version and the WebAssembly
target that `rust-toolchain.toml` names),
gcc (with the static libc), make, patch, git, Python 3; curl, unzip and xz for the downloads; `dash` and Google Chrome (as
`google-chrome`) for the tests. Without Chrome `tools/setup` ends with an error while printing versions, after
its work is done. Versions: [`docs/INFRA.md`](docs/INFRA.md). Disk: 1.4 GB for the image, about 100 MB for all
third-party downloads, some hundreds of MB for `build/` and `target/`. Time: the first `make image` took 39 s on the
development machine (at most three CPUs at a time), with the Docker image already built.

Everything that runs on the machine is compiled by our own compiler. Docker, usable without sudo, holds only the
judges (QEMU, RISC-V GCC) in a pinned image: some tests need it, and so does `make TOOLCHAIN=gnu`, the same
system built by GCC.

```sh
tools/setup                 # once: wasm target, and the image with the judges
tools/third_party/fetch doomgeneric freedoom   # once, 63 MB; without it the demo has no Doom
make demo                   # build build/demo/ and serve it on http://localhost:8000/
make demo PORT=9000
make demo-native            # the same system in this terminal; Ctrl-A x quits
```

`build/demo/` is self-contained: any static server that serves `.wasm` as `application/wasm` will do.
The page boots `rom.bin` + `disk.img` by default; `?kernel=URL` or `?rom=URL&disk=URL` select something
else (`ram`, `timebase`, `deterministic=1` are also read).

`make image` includes Doom when its source and data have been fetched, and otherwise only prints
`SKIP doom`. Type `doom`, then click the screen to play. Keys and options:
[`ports/doom/README.md`](ports/doom/README.md).

![Doom in the page](docs/img/doom-browser.png)

The machine starts on the console. `desktop &` starts the desktop on the screen; `wmctl quit` ends it.
After `touch /etc/start-desktop` it starts by itself at every boot (in the page the disk is forgotten on
reload, so there it lasts until then).

In the page, click the console to type into the serial port. `help` repeats the introduction that is shown at
boot; try `ls /bin`, `echo hi | cat`. The screen appears when a program presents a frame (`ktest fb` does); click it to
give it the keyboard and capture the mouse (`intest` prints the events, Escape ends it). Esc releases the mouse and
reaches the machine as well: Doom opens its menu, and on the desktop the window in front gets an Esc too.

Your own keyboard layout works without configuration, on the console and on the desktop: `ñ`, `ç`, accents
typed with two keys, the symbols behind AltGr or the Mac's Option. Games go by the position of the keys.

`tools/heavy` is for the shared development machine: it queues for one of three slots and caps memory and CPU
through `systemd-run --user`. On a machine of your own, leave out `tools/heavy timeout N` from any command in
these documents and run the rest. Never run the server under it: it would keep its slot for as long as it runs.

```sh
tools/heavy timeout 900 make image     # heavy: build
make serve                             # light: serve build/demo
```

## Tests

**Results of every suite** (external and own: passed, failed, excluded with the reason, and the
command that reproduces each) are in the generated table [`docs/SUITES.md`](docs/SUITES.md).
`tests/suites/run --list` shows the suites, `tools/heavy timeout N tests/suites/run SUITE` runs one
and `tests/suites/report` regenerates the table.

The external suites need their sources once: `tools/third_party/fetch`. Without them the Doom tests are skipped,
with a `SKIP` line.

```sh
tools/heavy timeout 900 make check                      # merge gate (fast tests of every layer)
tools/heavy timeout 900 make image                      # build the demo, then
tools/heavy timeout 300 tests/e2e/run                   # drive it in headless Chrome
tools/heavy timeout 900 make -C ports/doom all          # Doom's reference build for the host, then
tools/heavy timeout 400 tests/e2e/doom                  # play Doom in the page (SKIP without the reference)
tools/heavy timeout 300 tests/e2e/desktop               # use the desktop in the page
tools/heavy timeout 300 make -C web test                # page tests with a bare-metal guest
tools/heavy timeout 2000 make -C tests test             # image, e2e, Doom, riscv-tests, QEMU, kernel tests
```

One layer: `make -C DIR check` (quick) or `make -C DIR test` (full), with DIR one of `cc`, `libc`, `rom`,
`kernel`, `fs`, `net`, `user`, `desktop`, `ports/doom`, `rtl`, `web`; for the Rust crates
`cargo test --release -p n2d-hdl -p n2d-emu -p n2d-cosim`. One external suite: `tests/suites/run SUITE`
(`--list` names them).

The browser test boots the image, types commands with real key events, checks their output, mouse
capture, pause, reset and the error panel, and leaves screenshots in `build/e2e/`.

## Honest limits

- The page has no network: what the guest sends is dropped. The desktop's web browser opens the files of the disk there.
- The chip and the HDL are not on this path: the demo runs on the emulator only.
- The host gcc builds our compiler and the other tools that run on the host; GCC, binutils and QEMU judge ours in
  the tests.
- The console pane is not a VT100: it knows cursor left/right, erase and reset; colours are ignored.
- Disk writes in the browser are kept in memory and lost on reload.
- The emulator runs at about 330 MIPS as WebAssembly on the development machine; a slower host simply
  runs the guest slower than real time. The page shows the ratio.
- The browser test runs in headless Chrome only. Other browsers have not been tried.
