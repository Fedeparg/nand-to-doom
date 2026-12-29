# nand-to-doom — rules for every agent

A whole computer from scratch (own HDL → RISC-V chip → emulator → C compiler → OS → desktop → Doom in a browser tab).
Read `docs/BRIEF.md` once, then the contract(s) for your layer in `docs/contracts/`. `STATUS.md` says where things stand.

## Layout (one owner team per directory; stay inside the files your brief names)
- `contracts/n2d.def` → generated `include/n2d/defs.h` + `crates/n2d-defs` (run `tools/gendefs`); `include/n2d/abi.h`
- `crates/hdl` HDL + simulators · `rtl/` chip in NHDL · `crates/emu` fast emulator (native + wasm) · `crates/cosim` trace/lock-step
- `cc/` compiler, assembler, linker (C) · `libc/` libc + `libc/rt` runtime (C) · `rom/` boot ROM · `kernel/` · `fs/` · `net/` · `user/` · `desktop/` · `ports/doom/`
- `web/` static page · `tests/` external-suite runners · `tools/` host scripts · `third_party/` fetched, never committed
- Build output goes to `build/` (C) and `target/` (Rust); both are git-ignored.

## Hard rules
- **Own code**: never copy or translate code from existing compilers, kernels, libcs, CPUs, emulators. Public specifications are fine. Third-party suites/tools are judges only.
- **Contracts**: do not diverge silently. If the contract is wrong or incomplete, do the sensible thing, and flag it in your final report under "CONTRACT:".
- **N2D-C**: all C must follow `docs/contracts/SOFTWARE.md` §1 (C99, no GNU extensions, no inline asm).
- **Never weaken a test to make it pass.** Failures and exclusions are listed with reasons.
- **The machine is small** (10 cores, ~10 GB free, shared):
  - Anything heavy — `cargo`, `docker`/`tools/dk` runs longer than a few seconds, test suites, simulations, Chrome — runs as `tools/heavy timeout <secs> <cmd>`. Always with `timeout`. At most three heavy jobs at a time per project (1.8 GB and 2 threads each; `HEAVY_MEM=2700M` only for a job that really needs it): keep each one short (minutes), split long suites into chunks.
  - Never call `tools/heavy` from inside a script or Makefile (nesting deadlocks). Quick single-file host `gcc` compiles need no turn.
  - RISC-V GCC, QEMU, Csmith live in the Docker image: `tools/dk <cmd>` (see `docs/INFRA.md`).
  - Never stop processes you did not start; never `docker system prune`; no sudo; nothing outside this repo.
- **Git**: you work in your own worktree and branch. Small commits, one logical step each, English, no attribution lines. Do not push, do not touch `main`; the orchestrator merges. Do not edit files owned by other teams — if you need a change there, say so in your report.
- Each directory has a `Makefile` with `all`, `check` (fast, < 2 min, the merge gate) and `test` (full). Top-level `make check` runs them all.
- Code, comments, commits and docs in English.

## Final report (what the orchestrator reads; keep it under 15 lines)
Branch and last commit · what works, with the exact command that proves it · what does not · crutches in use · "CONTRACT:" notes · suggested next steps.

## Pruebas
La integración continua se hace en las máquinas virtuales de mi NAS con `probar` (`probar --help`), no en GitHub Actions: no lances, actives ni crees flujos para probar o compilar salvo que te lo pida. Publicar y firmar se quedan en GitHub.
Si no tienes la orden `probar` o no llega al NAS (por ejemplo, en una sesión en la nube), prueba lo que puedas ahí mismo y dime qué queda por probar en el NAS.
