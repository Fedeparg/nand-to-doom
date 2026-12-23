# Infrastructure

## Rules

- Everything heavy (cargo, `docker build`, test suites, Chrome) goes through
  `tools/heavy timeout <secs> <cmd>`, applied **by the caller**.
- No script or Makefile calls `tools/heavy` itself: nested calls deadlock.
- `tools/heavy` runs at most three commands at a time, each in a systemd user
  scope with 1.8 GB (`HEAVY_MEM`) and two CPUs. It needs `flock` and
  `systemd-run --user`. It exists because this machine is shared: elsewhere, run
  the same commands without `tools/heavy timeout <secs>`.
- Put `timeout` after `tools/heavy`, so waiting for a slot does not count. The
  slots are shared by every work tree of this project; a command that seems hung
  may only be queued.
- `make -n` builds nothing. Keep it so: make executes recipe lines that contain
  `$(MAKE)` even then, so write plain `make` after `tools/dk`.
- Never `docker system prune`; never remove images or containers this project did
  not create; never stop processes you did not start.

## Setup

```sh
tools/heavy timeout 1800 tools/setup     # image (if missing) + wasm target + versions
tools/third_party/fetch                  # third-party sources (network, not heavy)
tools/heavy timeout 600 docker build --memory 2g -t n2d-archtest:1 -f tools/docker/Dockerfile.archtest tools/docker
                                         # only for riscv-arch-test: adds the Sail reference model
```

Only the tests need this: the demo builds without Docker, and `cargo` fetches the wasm target by itself. Without Docker or Chrome,
`tools/setup` says which tests will not run.

`tools/setup` does not rebuild an existing image. After editing
`tools/docker/Dockerfile`, run `docker rmi n2d-toolchain:1` and run it again.

## Versions

| Where | What |
|---|---|
| host | cargo/rustc 1.100.1 with `wasm32-unknown-unknown` (pinned by `rust-toolchain.toml`), gcc 15.2.0, make 4.4.1, Docker 29.1.3 (no buildx), Python 3.14.4, Google Chrome 159.0.8154.58 |
| image base | `debian:trixie-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979` |
| image | `riscv64-unknown-elf-gcc` 14.2.0 (14.2.0+19), binutils 2.44, picolibc 1.8.10, QEMU 10.0.13, csmith 2.3.0, host gcc 14.2.0, make 4.4.1, git 2.47.3, Python 3.13.5, gdb-multiarch 16.3 |

Image `n2d-toolchain:1`: 1.42 GB on disk (338 MB compressed). The base is pinned
by digest; apt package versions are whatever Debian trixie serves at build time,
so a rebuild may pick up a point release. Trixie was chosen for QEMU 10.

## Building target code

`make TOOLCHAIN=n2d|gnu` chooses who compiles everything that runs on the N2D machine. It works at the
top level and in `libc`, `libc/rt`, `libc/math`, `rom`, `kernel`, `fs` (`target`), `user`, `user/mini`,
`desktop` and `ports/doom`; the choice reaches every make started from there. The definitions are in
`mk/toolchain.mk`; a new directory includes that file and uses its `TC_*` variables and `TDIR`.

| | `n2d` (default) | `gnu` (the reference) |
|---|---|---|
| tools | `ncc` (`ncpp`, `ncc1`), `nas`, `nld`, `nar`, `nnm`, `ndis` from `cc/`, rebuilt by the host gcc when their sources change; a new tool rebuilds the target objects | `riscv64-unknown-elf-` gcc 14.2 and binutils, in the container unless on `PATH` |
| output | `build/target-n2d` | `build/target` |
| container | never: `mk/no-container` stands in for `tools/dk` and fails | yes |
| optimisation | `N2D_OPT` (`-O2`); another level rebuilds the tree | per directory, `-O2` or `-Os` |
| tests run on | `n2d-emu`, user mode or whole machine | QEMU, and then `n2d-emu` for what QEMU lacks |

```sh
make -C kernel all                                      # with our tools; about a second
tools/heavy timeout 600 make -C kernel TOOLCHAIN=gnu all
tools/heavy timeout 600 make -C kernel check            # boots on n2d-emu
tools/heavy timeout 600 make -C kernel qemu-check       # QEMU as the judge of the same kernel
tools/heavy timeout 600 make -C libc qemu-test          # and of the libc programs
tools/heavy timeout 900 tests/toolchains/run            # both builds must print the same
tools/heavy timeout 600 tests/skeleton/run              # hello.c through every layer, circuit included
```

Still finer: `CC= AS= LD= AR= NM=` on the command line of one directory. Host programs (`mkdisk`, `mkfs.n2fs`,
...) are always built by the host gcc, in `build/host/bin` and `build/fs/bin`, for both.

## tools/dk

```sh
tools/dk riscv64-unknown-elf-gcc --version
tools/heavy timeout 600 tools/dk make -C some/dir
```

- Mounts the git toplevel of the current directory at the same path, keeps the
  cwd, runs as your uid:gid, `--rm`, no network (`DK_NET=1` enables it).
- Stdin is always forwarded: inside a `while read` loop add `</dev/null`.
- Limits: `DK_MEM` (2g, swap included), `DK_CPUS` (3).
- `DK_TIMEOUT=<secs>` also enforces the limit inside the container. Use it when
  something may SIGKILL the client (e.g. a test harness), which would otherwise
  leave the container running. `SIGTERM`, as sent by `timeout`, is forwarded.
- In a linked work tree the common git directory is mounted read-only: `git
  status`/`log` work inside, commits are made on the host.
- Only the current work tree is visible, plus the main checkout's `third_party/`
  (see the last section); a symlink to any other tree will not resolve.
- Start-up costs about 0.3-0.5 s. For many small jobs, call one script inside the
  container rather than `tools/dk` once per file.

## GNU toolchain facts

- Target flags: `-march=rv32ima_zicsr_zifencei -mabi=ilp32`. Both prefixes
  `riscv64-unknown-elf-` and `riscv32-unknown-elf-` work.
- **libgcc:** there is no exact rv32ima/ilp32 multilib. GCC picks `rv32ia/ilp32`
  for those flags, whose libgcc is built without M (software multiply/divide).
  `rv32im/ilp32` also exists. We do not plan to link libgcc.
- Only the `rv32i`, `rv32ia`, `rv32im`, `rv32iac`, `rv32imac` multilibs (GCC and
  picolibc) are kept in the image. Other rv32 `-march` values may fail to link.
- **QEMU:** only `qemu-riscv32` and `qemu-system-riscv32` are kept.
  `-cpu rv32,sstc=on` is accepted; `sstc=off` makes a
  `stimecmp` write trap and an unknown property is rejected.
- **riscv-tests:** `make -C isa XLEN=32 rv32ui-p-add` (copy the tree or build
  out of tree to keep `third_party/` clean). The `-p-` binaries end through
  HTIF: run them with `qemu-system-riscv32 -M spike -bios none -nographic
  -kernel X`, not `-M virt`.
- **riscv-arch-test (3.10.0, old framework):** tests are plain `.S` files that
  need `riscv-test-suite/env` plus our own `model_test.h` and linker script, and
  `-DXLEN=32 -DTEST_CASE_1`. They run in M-mode (not under `qemu-riscv32`).
  `riscof` is not used. The Sail reference model is not in this image but in
  `n2d-archtest:1` (see Setup); `tests/suites/run emu-arch-test` and
  `chip-arch-test` compare signatures with it. The newer ACT4 framework was not
  chosen because it needs that reference model.
- **Csmith:** headers in `/usr/include/csmith`. It reads or creates
  `platform.info` in the current directory; for rv32 write `integer size = 4`
  and `pointer size = 4` there first, in a scratch directory.
- **Reference programs with libc under qemu-riscv32:** picolibc with
  `--specs=picolibc.specs --oslib=semihost -nostartfiles` plus
  `tools/docker/smoke/start-user.S` and the `__flash`/`__ram` symbols shown in
  `tools/docker/smoke/run`. Program output arrives on **stderr**.

## Chrome and static server

```sh
tools/serve web 8000                      # 127.0.0.1; .wasm is application/wasm; port 0 = any
tools/heavy timeout 150 tools/chrome-shot http://127.0.0.1:8000/ shot.png --wait-ms 8000
tools/heavy timeout 150 tools/chrome-dump page.html
```

`--wait-ms` (default 5000) is Chrome's virtual time budget. `CHROME_TIMEOUT`
(60), `CHROME_SIZE` (`1280,800`), `CHROME_NO_SANDBOX=1` (not needed on this
host). Each run uses a throwaway profile. A timed-out run is retried once, so
give the outer `timeout` at least twice `CHROME_TIMEOUT` plus a margin. Keep the server's PID and kill only it.

## Verification (run on 2026-12-22/23)

| Command | Result |
|---|---|
| `tools/heavy timeout 300 tools/dk tools/docker/smoke/run` | all pass: freestanding C compiles and links with `-nostdlib`; rv32 `write`+`exit` ELF under `qemu-riscv32`; M-mode program on `virt` prints on the ns16550 and exits through sifive_test with `sstc=on`; `sstc=off` and a bogus property fail; libgcc resolves to `rv32ia/ilp32`; a Csmith program gives the same checksum on rv32 and on the host |
| riscv-tests `rv32ui`, `rv32um`, `rv32ua` (`-p-`) on `-M spike` | 61 passed, 0 failed (`rv32mi`/`rv32si` built, not run) |
| arch-test `I/add-01`, `M/mul-01`, `A/amoadd.w-01` on `virt` | build and run to the end (signatures not compared) |
| `tools/dk`: piped stdin, exit code, file owner, subdirectory, outside a repo, network off/on, `DK_TIMEOUT` | as described above |
| `tools/heavy timeout 5 tools/dk sleep 60` | returns after about 5 s, no container left |
| `tools/chrome-shot` / `chrome-dump` on local files and through `tools/serve` | PNG and DOM correct; a 3 s timer appears with `--wait-ms 8000` and not with 500; `instantiateStreaming` succeeds; 12 screenshots in a row succeeded |
| `tools/third_party/fetch` (all, then again) | about 100 MB; second run is a no-op |

One `chrome-shot` run, the very first on this host, hung until its 60 s timeout.
It did not recur; the tools now retry a timed-out run once.

## Shared third-party tree
There is one `third_party/` (about 100 MB), in the main checkout. `tools/third_party/fetch` writes there from any
linked work tree, `tools/dk` mounts it read-only inside every one of them, and builds and runners read it through
`N2D_THIRD_PARTY` (default: `$(git rev-parse --path-format=absolute --git-common-dir)/../third_party`; `fetch` obeys it
too). To try a new pin, fetch into another directory with that variable: a component at another version is replaced for
every work tree. Build suite outputs under your own `build/`, never inside `third_party/`.
