# Walkthrough of the documentation from a clean checkout

2026-12-23, 12:01–12:09, commit `3f9617c`, by a reader who had not seen the project before. The checkout was a linked
work tree with no `build/`, `target/` or `third_party/`. Host: the development machine, so Rust, Docker, Chrome and the
image `n2d-toolchain:1` were **already there**; what a bare host does is inferred, not observed.

**In the first pass nothing was built on purpose.** The heavy queue was full (three slots busy, five project jobs waiting), so sections 1 to 4
come from reading, light commands and dry runs. Section 5 is a second pass that built the demo and ran its browser tests; section 6
lists what is still not executed.

Tags: **[docs]** visible from the documentation alone; **[source]** found or confirmed in a script, Makefile or source
file; **[run]** seen by running a command. README, INFRA, STATUS, BRIEF, SUITES and THIRD_PARTY were read before any code; the
helper scripts and Makefiles from 12:02 on, before these notes were written, so only [docs] items are a pure stranger's view. "Applied" means changed in the commit that adds this file.

## 1. Log

| # | What the documentation says | What was run | Result | Time |
|---|---|---|---|---|
| 1 | `README.md` is the entry | read it | Line 8 "Doom does not run yet"; line 66 explains how to play it, line 70 is a picture of it | – |
| 2 | README → `docs/INFRA.md`, `STATUS.md`, `docs/BRIEF.md` | read them | The brief is in Spanish. `STATUS.md` contradicts itself in several places (section 3) | – |
| 3 | nothing: README does not mention it | read `docs/SUITES.md`, `docs/THIRD_PARTY.md`, `DECISIONS.md`, `rtl/README.md` | Found by listing the directory. `SUITES.md` is the most reliable page of all | – |
| 4 | README `tools/setup`; INFRA `tools/heavy timeout 1800 tools/setup` | `tools/setup` | ok; image already present, so the image build was **not** exercised. Versions equal INFRA's table | 1.5 s |
| 5 | STATUS `tools/gendefs --check` | same | ok | 0.03 s |
| 6 | README `make serve` | same, before any image | clear message: "no demo image: run 'make image' first", exit 2 | <1 s |
| 7 | INFRA `tools/dk riscv64-unknown-elf-gcc --version` | same | GCC 14.2.0, as documented | 0.9 s |
| 8 | SUITES `tests/suites/run --list` | same | lists 38 suites, every part "not run" in a fresh checkout | 0.1 s |
| 9 | README `tools/third_party/fetch doomgeneric freedoom` | same | ok, 63 MB, licences recorded in `third_party/MANIFEST.md` (removed afterwards) | 3.2 s |
| 10 | – | `N2D_THIRD_PARTY=/nonexistent make -C ports/doom check` | prints `SKIP doom`, exit 0 | <1 s |
| 11 | – | `make -n` on `demo`, `image`, `demo-native`, `check`, `test`, `all`, `ports/doom install` | **Not a dry run**: see B3 | – |
| 12 | paths and targets named in README, STATUS, INFRA, SUITES and the layer READMEs | looked each one up | All exist, except those STATUS "In progress" describes on other branches: `docs/SELFHOST.md`, `docs/LLM.md`, `mk/world.mk`, `tests/selfhost`, `tools/llm`, `user/llm` | – |

## 2. Blockers

**B1. `make demo` as documented gives a demo without Doom.** [docs][source][run]
The command block never fetched the game; a sentence further down did. The build prints one `SKIP doom` line among many
and succeeds. *Applied:* `tools/third_party/fetch doomgeneric freedoom` is now in the block, before `make demo`.
*Fixed since:* `tools/demo/mkimage` ends with "Doom: included" or "Doom: NOT included; run …".

**B2. On a clean checkout `make check` passes while skipping tests.** [source, not run]
`make -C kernel check` skips its emulator half and `make -C ports/doom check` builds the game but skips its tests when
`target/release/n2d-emu` does not exist. No earlier step builds that binary (before them only host C is built; `rtl` and `web`, later, build
the HDL tools and the wasm library); `cargo test` runs last. The
exit status is 0. This is the merge gate. *Applied:* README builds the emulator first.
*Request (Makefile):* begin `check` with `cargo build --release -p n2d-emu`, and print the number of skipped parts at the end.

**B3. `make -n` starts real builds.** [run][source]
Make executes recipe lines containing `$(MAKE)` even with `-n`. `ports/doom/Makefile:106` is `$(DK) $(MAKE) … objects`,
and the container does not receive the `-n`. During this review the dry runs compiled 72 libc, libm and librt
objects in containers and copied and patched Doom's sources (12:02:18–12:02:58), **outside `tools/heavy`**. The output was
deleted and no container was left. `libc/Makefile:166` has the same form. *Applied:* warning in INFRA.
*Request (Makefile):* write plain `make` after `$(DK)` in both, as `kernel/Makefile:18` and `user/Makefile:81` do: `-n` then only prints the line.

**B4. Prerequisites were incomplete.** [docs][source]
Not mentioned in README: host `gcc`, `patch` (`ports/doom/Makefile:72`), `git`, `curl`, `unzip`, `xz`; `dash` at `/usr/bin/dash` (`tests/user/host.py`); that the
browser must be called `google-chrome` (`chromium` is not tried); Docker without sudo; `flock` and `systemd-run --user`
for `tools/heavy`; the second image `n2d-archtest:1` for riscv-arch-test; any figure for disk. *Applied* in README
and INFRA. *Open:* how long `tools/setup` (image build) and the first `make demo` take. Nobody has written it down and it was not
measured here; whoever runs them next should add both numbers.

**B5. `tools/heavy` looked mandatory.** [docs]
Most documented commands start with it and nothing said what it does or that a stranger can drop it. On a host without a
systemd user session it cannot work. *Applied:* explained in README and INFRA.

**B6. In a linked work tree the documented fetch does not reach the demo.** [source]
`fetch` writes to the tree it runs in; `ports/doom/Makefile:17-18`, `tests/riscv-tests/run`, `tests/doom/run` and the arch-test
runner read only the main checkout's copy, while the compiler and chip runners look in both. An ordinary clone is not affected.
*Fixed since:* `fetch` writes to `${N2D_THIRD_PARTY:-<main checkout>/third_party}`, the directory the builds read. Tried in a linked work tree,
an ordinary clone, a copy without git, and with the variable set.

**B7. `make image` followed by `tests/e2e/doom` tests nothing.** [run]
STATUS and the header of the test gave that sequence. The test needs `build/host/ports/doom/doom-ref`, which `make image` does not build: it printed
`SKIP e2e doom: no reference build or no game data` and exited 0 in 0.1 s. `make -C ports/doom all` builds it in 6 s. *Applied:* README and STATUS.
*Requests (tests):* the suite `e2e-doom` (`tests/suites/suites.py`) and the target `e2e` of `tests/Makefile` have the same gap: insert `make -C ports/doom all`
after `make image`; the header of `tests/e2e/doom` should say so; without `doom-ref` but with Doom in the image the test should fail, not skip. Its own limit is
330 s, so the outer `timeout` must be 400, not the 300 of STATUS.

## 3. Misleading or stale

### README (applied; each one settled by the file in brackets)

| Said | Is |
|---|---|
| "Doom does not run yet", "No Doom … in the browser yet" | `make image` installs it when fetched [`Makefile`, `ports/doom/Makefile`]; the committed picture shows it in the page. It plays: section 5 |
| Desktop "planned" | `desktop/` is merged; not in the image [`Makefile`: `image` does not build it] |
| User programs are "a throw-away set (`user/mini`)", no history, completion or cursor movement | the image takes `user/` [`tools/demo/mkimage`]; the shell has all three [`user/sh/edit.c`]; four test programs still come from `user/mini` |
| libm and net "in progress", compiler "in progress" | present, with suites recorded in `docs/SUITES.md`: most pass, `cc-csmith` has 2 failures, `libc-math` is stale |
| Chip "in progress"; equivalence "to be shown" | lock-step suites exist and are recorded [`docs/SUITES.md`, `chip-*`] |
| everything linked with GNU `ld`; "our compiler does not build them yet" | the userland and Doom are linked by `nld` [`user/Makefile`, `ports/doom/Makefile`], the kernel, ROM and `user/mini` by GNU `ld`; GNU gcc is the **default** compiler, not the only one |
| console has "no cursor addressing" | it knows cursor left/right, erase and reset [`web/js/console.js`] |
| `make -C tests test`: "image, e2e, riscv-tests, kernel tests", 1500 s | also Doom in the browser and the QEMU comparison; its own Makefile says 2000 s [`tests/Makefile`] |
| `docs/img/shell.png` as the current state | old image: 50 MHz, `user/mini`. *Fixed since:* replaced by the picture of the second pass |

**Which compiler builds the demo:** GNU gcc in the container, for all C that runs on the machine. STATUS announces a
`TOOLCHAIN=n2d` default; no Makefile on this commit has that variable. README must change again when it lands.

### INFRA and THIRD_PARTY (applied)

- "run `fetch` in each work tree" against "fetched once into the main checkout", and an absolute path of one user's home.
  The second is what `tools/dk` does; now written once, without the path. The "about 100 MB" is right (97 MB measured).
- "Sail … **not** installed; compare signatures against QEMU": `n2d-archtest:1` has it and the suites use it.
- "the lock": there are three slots with memory and CPU limits.
- THIRD_PARTY did not say which parts the demo needs, nor that a demo image with Doom carries GPL code.

### STATUS.md (applied later, at the orchestrator's request; line numbers are those of `3f9617c`)

| Line | Says | Contradicted by | Proposed |
|---|---|---|---|
| 7 | "needs `tools/dk`, arriving with infra" | line 32 | delete the parenthesis |
| 11 | ncc "`-O0` only"; Csmith 354/400, 42 skipped | line 21 (optimiser merged); SUITES: 361 pass, **2 fail**, 37 skipped | "`-O0` to `-O2`"; replace counts by a link to SUITES |
| 14 / 22 | user tests 111 + 124 + 24 / 116 + 130 + 24 | each other; SUITES: 259 | keep line 22, drop the counts of 14 |
| 10 / 19 | chip simulation "~1 MHz" / "1.55 MHz" | each other | "1.55 MHz simulated" in line 10, if line 19 is confirmed |
| 27 | ncpp 10,215 tests | SUITES: 47,926 | say which is `check` and which is `test`, or link |
| 31 | "SKIPs until `crates/emu` is merged" | it is merged | "SKIPs until `target/release/n2d-emu` is built" |
| 49–52 | Next: chip team, D0, D1, wave 2 | mostly described as done in "Works" | delete the section or rewrite it |
| 56 | `kernel/compat` "until libc headers land" | line 28 | say why the directory is still there, or delete it |
| 62 | kernel lacks `link`, `chmod`, `utime`, `statfs`, process listing; `nld` output not executable | line 22, `kernel/syscall.c`, `kernel/proc.c`; `cc/ld/nld.c:239` sets the mode | delete |
| 63 | full kernel suite not in lock-step; riscv-arch-test not run | line 39; line 20 and SUITES (72/72); `rtl/README.md` also has torture programs raising external interrupts | keep only "no write buffer" |
| 66 | "Sockets return ENOSYS; `kernel/netdev.c` never exercised" | line 16; `kernel/socket.c`: only without a stack | delete |
| 68 | no Sail reference, signatures not compared | line 20, SUITES | delete |
| 72 | "table generated once runners exist" | `docs/SUITES.md` | link it |

"In progress" and "Pacing note" are notes between agents (ids, quotas). A newcomer cannot tell them from project
status: move them to a separate file.

### Other files (requests)

- `docs/SUITES.md` (generated): made at `9e5f488`, 106 commits before this one. `doom`, `e2e`, `emu-web` and `libc-math` are stale and
  `e2e-doom` and `chip-kernel` were not run, so **no current result in that table supports the headline claim** (Doom in the page); section 5 has one, run by hand. Command: `tools/heavy timeout 900 tests/suites/run e2e`, the same for
  `e2e-doom`, `doom`, `emu-web`, `libc-math`, `chip-kernel`, then `tests/suites/report`.
  "Desktop: no suite yet", but `make -C desktop test` and `tests/desktop/` exist. Two suites are marked FAIL (`cc-csmith`, `kernel`); STATUS explains both, in lines 11 and 40.
- The main checkout's `third_party/` also holds `tinystories` (93 MB), which `docs/THIRD_PARTY.md` on this commit does not list. The branch `llm` has the entry
  (source, commit, checksums, CDLA-Sharing-1.0) and the script that fetches it; nothing to do but merge.
- `ports/doom/README.md`: the speed table is "at the nominal 50 MHz"; the nominal rate is 100 MHz (decision 17). The advice to
  size the disk by hand predates `tools/demo/mkimage`, which computes it.

## 4. Missing explanations and nits

- **How to test one layer**, **where the pictures are**, **links to the other documents**: missing; *applied* in README.
- **No licence for our own code**, and none stated. Decided since: none for now (`DECISIONS.md` on `main`). README could say so in one line.
- **No architecture overview** beyond the two diagrams: nothing follows one program from `hello.c` to a pixel. A page of that kind
  would help more than any other addition. The contracts are precise but are reference text.
- `libc/`, `kernel/`, `cc/`, `fs/`, `net/`, `user/`, `desktop/`, `crates/*` have no README; some have `docs/`. Five lines each (what, how to test, where to read) would do.
- **Rust is not pinned** for users: CI installs 1.100.1, INFRA names it, but there was no `rust-toolchain.toml`. *Fixed since.* On a host that has 1.100.1 without the wasm target the first `cargo` or `tools/setup` downloads it (3.9 s here).
- `tools/setup` fails after the useful work if `google-chrome` is missing, although Chrome is only for tests [source: `set -e`]. *Request:* make that line optional.
- `.gitignore` says `third_party/`, which also matches `tools/third_party/`: a new file there would be ignored silently. *Request:* `/third_party/`.
- `make clean` leaves `target/` and `web/dist/`; say so or remove them.
- `docs/BRIEF.md` is in Spanish and half of it instructs agents. An English summary of the layer table would be enough.
- Before the repository is ever made public: BRIEF, STATUS and DECISIONS name people, hosts and quotas.

## 5. Second pass: the documented path, executed

2026-12-23, one step per job under `tools/heavy` (two CPUs and 1.8 GB on the host; what runs in the container has its own limit, three CPUs and 2 GB), Docker image and game data already present. Before each `make image`
there was no build output in the tree. "Queue" is the wait for a slot: a property of this shared machine, not of the project.

| Command | Commit | Result | Time | Queue |
|---|---|---|---|---|
| `tools/heavy timeout 900 make image` | `83fc854` | ok, "Doom: included", 41 MB in `build/demo` | 32 s | 4 min 20 s |
| `tools/heavy timeout 300 tests/e2e/run` | `83fc854` | PASS, 13 checks | 4.0 s | 6 min 50 s |
| `tools/heavy timeout 300 tests/e2e/doom` | `83fc854` | **SKIP, exit 0** (B7) | 0.1 s | 5 min 15 s |
| `tools/heavy timeout 900 make -C ports/doom all` | `83fc854` | ok, reference built | 5.8 s | 14 min |
| `tools/heavy timeout 400 tests/e2e/doom` | `83fc854` | PASS, 7 checks | 35 s | 2 min 46 s |
| `tools/heavy timeout 900 make image` | `11765d2` | ok, "Doom: included", 52 MB; it now also builds our toolchain and the language model | 39 s | 0 |
| `tools/heavy timeout 300 tests/e2e/run` | `11765d2` | PASS, 13 checks | 4.1 s | 17 s |
| `tools/heavy timeout 900 make -C ports/doom all` | `11765d2` | ok | 6.3 s | 46 s |
| `tools/heavy timeout 400 tests/e2e/doom` | `11765d2` | PASS, 7 checks | 36 s | 0 |
| `make image` with `N2D_THIRD_PARTY=/nonexistent` (no game data) | `d381a68` | ok, exit 0, 21 MB; `SKIP doom` is line 384 of 611, the last line is now "Doom: NOT included; run …" (B1) | 29 s | 28 s |

`11765d2` is this branch with `main` merged. In the last run the title page, ten frames of a new game and tic 700 of demo 1 were equal, pixel by pixel, to the reference;
play ran at 47.4 frames per second and 99 % of real time, the demo at 38.9 and 100 %; the browser played 143,607 sound frames, 143,594 of them not silent. Headless Chrome
only: nobody looked at or listened to a normal window. `build/` was 157 MB and `target/` 20 MB after `make image`.

All timeouts in README were more than enough for these steps.

## 6. Documented commands still not executed

- `tools/setup` on a host without the image (it cannot be tried without deleting the one others use), so **the time of the first image build is still unknown**;
  `docker build … Dockerfile.archtest`
- `make demo`, `make demo-native` and `make serve` themselves (their parts ran: `make image`, and the page through the tests' own server); the
  options `?kernel=`, `?rom=`, `?disk=`
- `make check`, `make test`, `make all`, and `check` and `test` of each layer: B2 is still a reading of the Makefiles
- `make -C web test`, `make -C tests test`, any `tests/suites/run SUITE`
- `tools/third_party/fetch` for riscv-tests, riscv-arch-test and gcc-c-torture (the other three were fetched)
- `tools/chrome-shot`, `tools/chrome-dump`, `tools/docker/smoke/run`, every other proving command of STATUS

Not checked for that reason: 330 and 470 MIPS and all test counts not in section 5.

## 7. Third pass: `make demo` from a clean clone

2026-12-23, evening, `main` at `f42c01a`. `git clone` into an empty directory, with an empty `RUSTUP_HOME` and `CARGO_HOME`, and with `docker` and
`google-chrome` hidden from the `PATH` until the browser tests. Section 6 left these commands open.

| Command | Result | Time |
|---|---|---|
| `tools/third_party/fetch doomgeneric freedoom` | ok, 63 MB | 3 s |
| `tools/setup` | **failed**, exit 127: without Docker it stopped before it added the wasm target | – |
| `make image` | ok, "Doom: included"; `rustup` fetched 1.100.1 and the target by itself (700 MB on disk) | 42 s |
| `make demo PORT=18473` | ok, listens on 127.0.0.1 | 4 s |
| the scenario of `tests/e2e/doom` against that server | all steps: 47 frames per second in play, 99 % of real time | 40 s |
| `tests/e2e/desktop --url` against that server | PASS, 11 checks | 15 s |
| `tests/e2e/run` | PASS, 16 checks | 5 s |
| `make demo-native` | ok; `llm -seed 1` prints the story of `docs/LLM.md` | – |
| `make skeleton` | PASS, all five stages | – |
| `make TOOLCHAIN=gnu image`, then `tests/e2e/run` (with Docker) | ok, PASS | – |

What it changed: the demo needs neither Docker nor `tools/setup`, so README no longer asks for them first; `tools/setup` names what is missing and goes on; README
says that it must be a git clone (`tools/demo/srclist` asks git for the sources) and that `flock` is needed. Also found: `tests/suites/report` in any other
directory than the one the suites ran in called five of them stale, because the absolute path of the emulator was part of what identifies a run.

Still not executed: the image build in `tools/setup`; a host that is not this one; any system but Linux on x86-64; `make -C tests test` as a whole.
