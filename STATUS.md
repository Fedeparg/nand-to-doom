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
- HDL independently reviewed (`docs/reviews/hdl.md`): no wrong gate or value found; `nhdl equiv` was random testing documented as proof (missed 10 of 56 seeded single-gate faults) and is now a SAT proof for all 24 chip modules incl. `Machine`.
- **Self-hosting fixed point** (the final boss), verified on main: `tools/heavy timeout 1500 tests/selfhost/run gen0 hello gen1 gen2 compare` → 160 files identical (7,589,156 bytes) in generations 0 (host), 1 and 2, 0 differ; gen2 is 37.3 G instructions. Rebuilt inside: toolchain, libs, kernel, ROM, userland, fs tools, desktop, Doom. Not rebuilt inside: `/bin/llm`, test suites, Rust. Limits in `docs/SELFHOST.md` (gen1/gen2 desktop and Doom compared, not run; host GCC builds gen0's tools; `mkdisk -u` not atomic).
- Design only: `docs/design/net-reassembly-wscale-sack.md`.
- Small language model merged (`docs/LLM.md`): `/bin/llm`, 2.28 M parameters, int8 weights, own integer inference; trained on the NAS GPU with PyTorch as a tool (decision 21), C reference trainer matches its loss to 12 digits; held-out perplexity 3.720 float / 3.725 integer; 10.4 M instructions per token = 9.6 tok/s at 100 MIPS (team-reported): `tools/heavy timeout 900 make -s -C user/llm test`.
- Desktop merged (window server, terminal, editor, file manager, web browser, Doom from the menu; `docs/img/desktop.png`): `tools/heavy timeout 900 make -C desktop test` → host 16/16, emulator 9 steps against goldens. Not in the demo image yet.
- Chip parity fix merged (`pte_ok`); emu-diff 201/201 and torture 200/200 in lock-step, Doom on the circuit 547 M records equal (`docs/img/doom-circuit.png`), simulation 1.55 MHz (team-reported); `make -C rtl check` green on main.
- Suites table: `docs/SUITES.md` (`tests/suites/run`, `tests/suites/report`); riscv-arch-test vs Sail 72/72 on emulator and chip (41 excluded).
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
As of 2026-12-23 ~11:15, after the VM reboot (10 cores; three heavy slots). Agents work on branches `worktree-agent-<id>` (pushed at the stop); resume with SendMessage to the id.
- **integration** `ac0ce87a3dd511d63` (Opus medium): gates at ncc -O2 on the merged tree, convert desktop, flip default to `TOOLCHAIN=n2d`, desktop into the image (console boot stays default).
- optimiser follow-up `a537c816eb4c95750`: merged (ncc1 compiles itself at -O2 in 9.7 s at 100 MIPS; c-torture 1593/0 and Csmith 0 failures per level, team-reported, partly from before the two review fixes with an assembly diff as the bridge).
- chip follow-up `a533f54befb2ec7e1`: done and merged. Left: repeat `rtl/tests/long kernel 1200` (about 5 runs, delete `build/rtl/long` first) with the current kernel/ROM — the 62/62 lock-step run (4.2 G records) covers the kernel from before the kernel review; write buffer for CPI.
- **suites table + CI** `a093b5bcaa792e32b` (Sonnet): merged once; completing runs (fs-long, libc-math, kernel, doom, e2e, emu-web, chip-kernel, desktop), kernel `tty` ^C timeout at -O0.
- reviews → `docs/reviews/`: compiler `a1b2fea73535a2377` (Fable high); HDL `a24e3c4b1b7c0c58d` (Opus high); fs + net + shell `a27ee71407367c4c2` (Opus high; first the data-loss suspects `rm -r ../`, `cp -r . sub`).
- wave 4 (launched 23 Dec ~12:15, all effort xhigh, mostly reading; they yield the heavy queue to the teams above): kernel isolation review `a725798a0762cd04c` (Fable) → `docs/reviews/kernel-isolation.md`, incl. gating `/dev/kstat`; second independent optimiser review `ab0677c1d8df0590d` (Fable) → `docs/reviews/compiler-optimiser-2.md`; desktop + browser review `ae26b1cc539c4b16f` (Opus) → `docs/reviews/desktop.md`; designs only: net reassembly/window scale/SACK `a1a3d86c3c2e59432` (Opus) → `docs/design/`, chip write buffer `a37ac9249fcde8c5b` (Opus) → `docs/design/`; README walkthrough from a clean clone `a4b97e7c852ecb909` (Opus) → `docs/reviews/readme-walkthrough.md`.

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
- **Kernel fuzz hangs** (open): `fuzz 1 10` and `fuzz 100 10` hang in QEMU, also with a GCC-built kernel, so `make -C kernel check` can time out; seen by three agents; suspected in the new shm/pty/AF_LOCAL code, unproven. Assigned to the kernel isolation reviewer.
- fs/net/shell review done (`docs/reviews/fs-net-userland.md`). Still open: full fsck repair (specified only), no `expr`/umask/`getopts`/`readonly`, make sees whole-second file times, `tests/user/host.py` silently falls back to host tools; long `make -C fs test` / `make -C net test` not re-run after the fixes.
- Compiler review (in progress) found two silent miscompiles at -O1/-O2 that c-torture and Csmith missed (fixed on main, `cc/tests/regress/rv-escape-phi.c`, `rv-param-narrow.c`); anything built with ncc -O1/-O2 before that must be rebuilt, and more may exist until the review ends.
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
