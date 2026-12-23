# Status

Updated by the orchestrator at every merge. A new session must be able to continue from this file,
`DECISIONS.md`, `docs/BRIEF.md` and `docs/contracts/`.

## Works (with the command that proves it)
- Runtime library `libc/rt` (71 functions, 0 mismatches against the host FPU over 100M vectors per op): `tools/heavy timeout 300 make -C libc/rt check` (needs `tools/dk`, arriving with infra).
- Fast emulator `n2d-emu` (native + wasm, user mode, web page): `tools/heavy timeout 400 cargo test --release -p n2d-emu -p n2d-cosim`; riscv-tests 140 pass / 0 fail / 4 excluded: `tools/heavy timeout 300 tests/riscv-tests/run`; page test: `tools/heavy timeout 300 make -C web test`. ~470 MIPS native, ~330 MIPS wasm.
- **Browser demo**: our kernel boots to its shell in a browser tab with the n2fs disk as root. Humans: `make demo` then open http://localhost:8000/ ; agents: `tools/heavy timeout 900 make image && make serve` (never run the server under `tools/heavy`); e2e in headless Chrome: `tools/heavy timeout 300 tests/e2e/run`. Screenshot: `docs/img/shell.png`. Root FS content is listed in `tools/demo/mkimage`.
- **Chip**: the whole machine in NHDL (`rtl/`, 105k NAND + 7.4k flip-flops; RV32IMA M/S/U, Sv32+TLB, CSRs, CLINT, PLIC, UART and all N2D devices, optional caches). `tools/heavy timeout 600 make -C rtl check` (equiv on 24 modules, hello on gate+fast in lock-step with the emulator); `make -C rtl riscv-tests` (140 pass / 0 fail / 4 excluded, all traces equal to the emulator's); `make -C rtl torture SEEDS=60`; boots our kernel from ROM+disk and passes the 62-test suite: `target/release/n2d-chip --stats --rom build/target/rom.bin --disk build/quick.img --max-cycles 2000000000 -` (~10 min, ~1 MHz simulated).
- **Own C compiler `ncc`** (ncpp → ncc1 → nas → nld; 12.4k lines of N2D-C, `-O0` only): gate `tools/heavy timeout 300 make -C cc check`. gcc.c-torture execute: 1593 pass / 0 fail / 131 excluded (reasons in `cc/tests/exclude-c-torture.txt`): `cc/tests/run-c-torture`; c-testsuite 220/220: `cc/tests/run-c-testsuite`; self-compile byte-identical: `cc/tests/run-selfhost`; ABI interop with GCC: `cc/tests/run-abi 20 500`; Csmith: `cc/tests/run-csmith` (354/400 pass, 42 skipped, open: seed 1043 = UB in the test, seed 3036 timeout inconclusive); kernel built with only our toolchain boots and passes its suite on QEMU: `cc/tests/run-kernel`. No-GNU hello: `P=$PWD/build/host/bin; make -C libc all CC=$P/ncc AS=$P/nas ASFLAGS= AR=$P/nar GCCFLAGS=` then `ncc hello.c` under `n2d-emu --user`.
- **Doom in the browser tab (D1 reached)**: `tools/heavy timeout 900 make image && make serve`, open the page, type `doom`. e2e in headless Chrome, canvas pixels equal the host reference build: `tools/heavy timeout 300 tests/e2e/doom` (47 fps in play, 100 % real time at the 100 MHz timebase, sound reaches WebAudio). Screenshot `docs/img/doom-browser.png`. Music: own MIDI synth.
- **Doom runs on our kernel + libc + emulator** (GCC-compiled for now, linked by our `nld`): all four Freedoom demos match an x86-64 reference build at every tic (frame, palette and game-state hashes): `tools/heavy timeout 900 make -C ports/doom test`; quick: `make -C ports/doom check`. 1.7–2.1 M instructions per frame with GCC -O2.
- Own userland (`user/`: init, a real `sh` with line editing/scripts/functions, ~55 utilities incl. grep/sed/find/diff/less, and our own `make`), linked with our `nld`: `tools/heavy timeout 590 make -C user test` (111 host differential cases vs dash/coreutils; 124 + 24 in-system cases on n2fs root under n2d-emu).
- Own libm (`libc/math`, all C99 real functions except erf/gamma/fma; ≤ 1 ulp on sampled exact judge; table in `libc/math/ACCURACY.md`): `tools/heavy timeout 300 make -C libc/math check`. Link order: `libm.a libc.a librt.a`.
- Own TCP/IP stack n2net + kernel sockets + emulator virtual gateway (10.0.2.2: DHCP, DNS, built-in HTTP, NAT to host only for ports named with `--net-host PORT,...`, LAN with `--net-lan`): `make -C net check`; `tools/heavy timeout 590 make -C net test` (ASan, Linux TAP interop 37/37); in-system `nettest` inside `make -C kernel test`.
- Kernel independently reviewed (`docs/reviews/kernel.md`: 0 critical/high, 4 medium + 8 low fixed with tests; in-system syscall fuzzer in `make -C kernel check/test`).
- ncc optimiser merged (`cc/docs/PERF.md`): at -O2, 1.03x GCC -O2 retired instructions (geomean of 9 benchmarks), Doom demo3 1.68 M instr/frame vs GCC 1.74; c-torture 1593/0 (131 excluded) and Csmith 0 failures at -O1/-O2 (team-reported).
- Demo image boots the real userland (`build/target/root`) and carries `/usr/src`; syscalls linkat/fchmodat/utimensat/statfs/procinfo added (decision 20); `make -C user test`: 116 host, 130 target, 24 console.
- Toolchain + libc independently reviewed (`docs/reviews/toolchain-libc.md`; `make -C cc/cpp test` 0 failed after the fixes).
- Emulator independently reviewed (`docs/reviews/emulator.md`): random-program differential against QEMU, 401 equal / 0 different: `tools/heavy timeout 600 tests/emu-diff/run 1 400`.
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
**Stopped for a VM reboot on 2026-12-23 ~10:35** (6 → 10 cores). Every agent committed and stopped; all branches are pushed (`worktree-agent-<id>`). Nothing below is merged unless it says so. Resume each agent with SendMessage to its id (transcripts survive); if that fails, start a new agent on the branch with the "remaining" text.

Ready to merge after one gate on the merged tree:
- **desktop** `a7ac783aec8af3a15` @ `a2ca6aa` (Opus high): D1–D6 done; desktop test host 16/16, emulator 9/9, kernel/libc checks green. Cut: `make -C user test`. On merge: add `make -C desktop install` to the root `image` target, decide `/etc/start-desktop`; review hand-made merge commits `d1390a2`, `a2ca6aa` (syscalls shm_create 1029, openpty 1030, AF_LOCAL, new ioctls, SIGWINCH).
- **chip follow-up** `a533f54befb2ec7e1` @ `8864096` (Opus medium): `pte_ok` fix, emu-diff 201/201 and torture 200/200 in lock-step, speed 1.0 → 1.55 MHz. Before merge: `tools/heavy timeout 900 make -C rtl check`. Remaining: kernel suite in lock-step (3.59 G records, 60/62, resumes from checkpoint in its worktree `build/rtl/long`: `rtl/tests/long kernel 1200`), torture/emu-diff again after merge, time-stamped NET event in `crates/emu` (harness currently nudges NET frames that land on an interrupt entry). Doom on the circuit: 547 M records equal, `docs/img/doom-circuit.png`.
- **suites table + CI** `a093b5bcaa792e32b` @ `0bc6394` (Sonnet): `tests/suites/run|report`, `docs/SUITES.md`, CI workflow (never observed on GitHub). arch-test vs Sail 72/72 emulator and chip. Remaining: `tools/heavy timeout 900 tests/suites/run --budget 840 fs-long libc-math kernel doom e2e e2e-doom emu-web`, then `chip-kernel`, then `tests/suites/report`. Open: kernel `tty` test timed out once at -O0 (flaky or real unknown).

Not ready:
- **integration** `ac0ce87a3dd511d63` @ `8aad4c7` (Opus medium): all gates green with ncc -O0 on an older main; default still `TOOLCHAIN=gnu`. Remaining: `tools/heavy timeout 1700 bash tools/wip/gates.sh a` (then b, c, d, e) at -O2 on the current merge, fix, flip default (`git revert 7a4349f`, keep `N2D_OPT ?= -O2`), docs wording, delete `tools/wip`, convert desktop.
- **optimiser follow-up** `a537c816eb4c95750` @ `2b41243` (Opus high): compile time -O2 15.6 → 9.7 s for ncc1 at 100 MIPS, inlining limit, long-branch fix. Do NOT merge before its suites rerun (`build/job.sh`, `build/doomkernel.sh`, `build/asan.sh` in its worktree): c-testsuite, c-torture, selfhost, abi, kernel per level, Csmith from seed 30001.
- **self-hosting** `a28fe67c36b07297f` (Opus high): no commits yet; draft of `mk/world.mk` only in its transcript — resume, do not respawn.
- **language model** `a58b2f33142c3c5ca` (Opus high): no commits yet; plan fixed (int8 weights, ~1.2 M params, own trainer; corpus TinyStories, licence CDLA-Sharing-1.0 — share-alike, check what that means for committed weights).
- reviews, notes only so far: compiler `a1b2fea73535a2377` @ `93c109e` (Fable high; lead: 11 c-torture exclusions look stale); HDL `a24e3c4b1b7c0c58d` @ `1949fef` (Opus high; 8 unconfirmed candidates, mainly `equiv` is random simulation but documented as proof); fs + net + shell `a27ee71407367c4c2` @ `16d889f` (Opus high; 15 unproven suspects in its notes, worst: `rm -r ../` past the refusal, `cp -r . sub` endless, directory cycle in a hostile image hangs `do_rename`).

Verified on `main` just before the stop: cc/as, cc/ld, cc/ar, cc/cpp, libc, cc checks; kernel check on the emulator 14/14 + net 6/6; `make -C user test`; `make image`; `tests/e2e/run`; `tests/e2e/doom` (after `make -C ports/doom host`).

## Pacing note
The 5-hour usage window was exhausted at ~02:00 on 2026-12-23 with 12 agents in parallel; all agents were resumed at 04:40 (their transcripts survive: resume with SendMessage to the agent id, do not respawn). The three reviewers (kernel, emulator, libc+toolchain; branches with no commits yet) are held back until the producing teams report, to keep the window for the demo path.

## Next
- Chip team (RV32 core in NHDL) as soon as `docs/hdl/LANGUAGE.md` exists.
- D0 walking skeleton: hello.c through ncc → kernel → emulator (native + browser) and circuit.
- D1 Doom on the emulator with the GCC-built stack (needs emulator + libc + kernel or bare-metal shim).
- Wave 2: net stack, libm, userland (shell, coreutils), optimiser, desktop, external-suite table, cosim lock-step, CI.

## Crutches currently in use
- Default builds of libc, kernel, userland, Doom still use GNU gcc (Docker) as the compiler; `ncc` can already build libc and the kernel. Switching the default is the integration team's job.
- GNU gcc/as/ld (Docker) build the kernel, ROM, `user/mini` and librt. `kernel/compat/std{int,def}.h` until libc headers land.

## Known problems
- **Chip/emulator mismatch (being fixed)**: emulator now page-faults on non-leaf PTEs with D/A/U set (spec, QEMU); `rtl/core/core.nhdl` `pte_ok` still follows them. `make -C rtl check` does not cover it.
- Doom in a real (headed) browser untested: first Esc probably releases pointer lock before reaching the game; nobody has listened to the audio/music.
- Kernel lacks `link`, `chmod`, `utime`, `statfs`, process listing (follow-up in progress); `nld` writes outputs without the execute bit. Both block an in-system self-rebuild.
- Chip: full kernel suite was run on the circuit but not in lock-step (longest lock-step kernel run: 44M records); random torture programs raise no external interrupts; riscv-arch-test not run; no write buffer (CPI ~5 with slow RAM + caches).
- Network stack lacks IP reassembly, window scaling, SACK, IPv6. WASM gateway compiled but not yet run in a browser.
- `/dev/kstat` lets any process halt the machine (test hook): restrict before release.
- Sockets return ENOSYS; `kernel/netdev.c` never exercised (net stack is wave 2).
- Kernel device tests (disk, fb, audio, /mnt) return early on QEMU and count as ok; only emulator runs exercise them.
- riscv-arch-test is fetched as a subset (I, M, A, Zifencei, privilege); no riscof/Sail reference installed yet, so signatures are not compared.
- `tools/setup` image-build branch untested (image was built with the same command by hand).

## External suites
- (table generated by `tests/` once runners exist)
