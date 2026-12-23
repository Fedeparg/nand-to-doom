# Status

Updated by the orchestrator at every merge. A new session must be able to continue from this file,
`DECISIONS.md`, `docs/BRIEF.md` and `docs/contracts/`.

## Works (with the command that proves it)
- Runtime library `libc/rt` (71 functions, 0 mismatches against the host FPU over 100M vectors per op): `tools/heavy timeout 300 make -C libc/rt check` (needs `tools/dk`, arriving with infra).
- Fast emulator `n2d-emu` (native + wasm, user mode, web page): `tools/heavy timeout 400 cargo test --release -p n2d-emu -p n2d-cosim`; riscv-tests 140 pass / 0 fail / 4 excluded: `tools/heavy timeout 300 tests/riscv-tests/run`; page test: `tools/heavy timeout 300 make -C web test`. ~470 MIPS native, ~330 MIPS wasm.
- Own HDL "NHDL" (`docs/hdl/LANGUAGE.md`, `docs/hdl/TOOLS.md`): parser, checks, elaboration to NAND2+DFF+memory macros, `gate` and `fast` simulators (fast JITs to x86-64; ~0.9 MHz on a 50k-NAND design), `equiv`: `tools/heavy timeout 300 cargo test -p n2d-hdl --release`.
- Own file system n2fs (journaled; 913k simulated power cuts, model-differential, corrupted-image fuzzing): `tools/heavy timeout 300 make -C fs check`. Format: `docs/contracts/FS.md`.
- Own preprocessor `ncpp`: 10,215 differential tests vs GCC, 0 failed: `tools/heavy timeout 170 make -C cc/cpp check`; full: `tools/heavy timeout 400 make -C cc/cpp test`.
- Own libc (37 headers, stdio/printf/scanf, malloc, POSIX layer, crt0; libgcc no longer linked): `tools/heavy timeout 600 make -C libc check`; `make -C libc qemu-test`; `make -C libc kernel-test`.
- Kernel boots on our emulator from ROM + disk image; suite 62/62, input events: `tools/heavy timeout 600 make -C kernel check EMU=$PWD/target/release/n2d-emu`.
- Own binutils `nas`/`nld`/`nar`/`ndis`: `make -C cc/as check && make -C cc/ld check && make -C cc/ar check`; full interop matrix vs GNU: `tools/heavy timeout 900 make -C cc/as test`, `tools/heavy timeout 600 make -C cc/ld test`.
- Kernel (S-mode, Sv32, processes, pipes, signals, tty, VFS, ramfs/initrd, drivers, boot ROM, `user/mini` shell): boot + 62-test suite + tty + shell pass on QEMU: `tools/heavy timeout 600 make -C kernel check` (emulator part SKIPs until `crates/emu` is merged; then pass `EMU=target/release/n2d-emu`).
- Infra: image `n2d-toolchain:1` (GCC 14.2, QEMU 10.0), `tools/dk`, shared `third_party/`, Chrome helpers. `tools/heavy timeout 300 tools/dk tools/docker/smoke/run`. See `docs/INFRA.md`.
- Contracts v1 fixed: `docs/contracts/{MACHINE,SOFTWARE,WASM,HDL}.md`, `contracts/n2d.def`, `include/n2d/abi.h`. `tools/gendefs --check`.

## In progress
Wave 1, launched 2026-12-23 ~00:30, one agent per team, each on its own worktree branch under `.claude/worktrees/` (branches `worktree-agent-*`); the orchestrator merges on completion:
- compiler core (Opus high): `cc/ncc1`, `cc/driver`, `cc/tests`.
- chip (Opus high): `rtl/`, `crates/chip-tb`.
- net (Opus medium): `net/`, `kernel/n2net_glue.c`, `crates/emu/src/net/` gateway.
- libm (Sonnet): `libc/math`.
- Doom port (Opus medium): `ports/doom`, `tests/doom`.
- userland (Sonnet): `user/` (shell, coreutils, make), `tests/user`.
- reviewers (Opus): kernel, emulator, libc+cpp+binutils → `docs/reviews/`.
- demo integration (Sonnet): top-level `make demo`, kernel in the browser.

## Session cut (usage limit) on 2026-12-23 ~02:00
Agents may have been cut mid-work. Their branches/worktrees (under `.claude/worktrees/`), unmerged, to be reviewed, finished and merged by the next session:
- : Makefile tests/Makefile tests/e2e tools/demo web/index.html  (4 commits ahead; uncommitted files: 2)
- : tests/user user/Makefile user/bin user/etc user/home  (1 commits ahead; uncommitted files: 0)
- : libc/math  (4 commits ahead; uncommitted files: 0)
- : crates/emu kernel/Makefile kernel/main.c kernel/n2net_glue.c net/Makefile  (6 commits ahead; uncommitted files: 0)
- : ports/doom tests/doom  (4 commits ahead; uncommitted files: 0)
- :  (0 commits ahead; uncommitted files: 0)
- :  (0 commits ahead; uncommitted files: 0)
- : Cargo.lock crates/chip-tb crates/hdl docs/hdl rtl/Makefile  (14 commits ahead; uncommitted files: 35)
- :  (0 commits ahead; uncommitted files: 0)
- : cc/Makefile cc/docs cc/driver cc/ncc1 cc/tests  (18 commits ahead; uncommitted files: 0)
- :  (0 commits ahead; uncommitted files: 0)
- :  (0 commits ahead; uncommitted files: 0)
Teams by branch content: `cc/ncc1`+`cc/driver` = compiler core; `rtl/`+`crates/chip-tb` = chip; `net/` = TCP/IP; `libc/math` = libm; `ports/doom` = Doom; `user/` = userland; top-level Makefile/`web/`/`tests/e2e` = demo; `docs/reviews/` = reviewers. The HDL branch `worktree-agent-a935492a243d910c7` is already merged (worktree can be removed).

## Next
- Chip team (RV32 core in NHDL) as soon as `docs/hdl/LANGUAGE.md` exists.
- D0 walking skeleton: hello.c through ncc → kernel → emulator (native + browser) and circuit.
- D1 Doom on the emulator with the GCC-built stack (needs emulator + libc + kernel or bare-metal shim).
- Wave 2: net stack, libm, userland (shell, coreutils), optimiser, desktop, external-suite table, cosim lock-step, CI.

## Crutches currently in use
- GNU gcc/as/ld (Docker) build the kernel, ROM, `user/mini` and librt. `kernel/compat/std{int,def}.h` until libc headers land.

## Known problems
- `/dev/kstat` lets any process halt the machine (test hook): restrict before release.
- Sockets return ENOSYS; `kernel/netdev.c` never exercised (net stack is wave 2).
- Kernel device tests (disk, fb, audio, /mnt) return early on QEMU and count as ok; only emulator runs exercise them.
- riscv-arch-test is fetched as a subset (I, M, A, Zifencei, privilege); no riscof/Sail reference installed yet, so signatures are not compared.
- `tools/setup` image-build branch untested (image was built with the same command by hand).

## External suites
- (table generated by `tests/` once runners exist)
