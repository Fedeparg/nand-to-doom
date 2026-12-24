# nand-to-doom: the commission

A whole computer from scratch, from the logic gate to Doom, that works in a browser tab. Everything from the chip to the desktop is our own code.

This is the brief the project was built from, by AI agents coordinated by an orchestrator, one team per layer. It is kept as it was given, translated and without the notes that only concerned the machine and the accounts it ran on.

## Layers

| Layer | What is built | Judge |
|---|---|---|
| Hardware language | Own HDL, elaborated to gates, with a simulator faithful to the circuit | own tests and equivalence |
| Chip | RISC-V CPU (proposed: RV32IMA, M/S/U modes, Sv32), caches, MMU, interrupts, video, sound, disk, network, keyboard and mouse | riscv-tests and riscv-arch-test |
| Fast emulator | The same machine, to play on; native and WebAssembly | instruction by instruction against the circuit and against QEMU |
| Compiler | Full C with an optimiser, assembler, ELF linker and libc | gcc c-torture, c-testsuite and random programs (Csmith) against GCC |
| Operating system | Boot, kernel, processes, virtual memory, journaled file system, TCP/IP and shell | POSIX tests, fuzzing and simulated power cuts |
| Desktop | Windows, terminal, editor and a simple web browser | end-to-end tests with screenshots |
| Final | Doom compiled with our compiler, on our system and our machine, in the browser | a playable game; a demo replayed and compared with a reference |

**Final boss:** the system recompiles itself inside itself, to a fixed point (two generations identical byte for byte). **Extra:** a small language model running on top.

## Starting decisions (change them only with a written reason)

- HDL, simulators and host tools in Rust, with as few dependencies as possible.
- **Compiler, libc, kernel and programs in C**, so that the system can host itself. It starts with GCC and is then compiled with ours.
- Truly own code: no code is copied or translated from existing compilers, kernels or CPUs. Public specifications are used. Third-party suites and tools are judges only.
- Doom (GPL code, for example doomgeneric) and the Freedoom data are third party: they are downloaded by a script, with version and licence noted, and only the adaptation layer is written.
- The circuit will be too slow to play on: the game is played on the fast emulator, and it is shown by comparison that both behave the same. One is never presented as the other.

## Order

1. **Contracts first:** ISA and extensions, memory map, devices, ABI, executable format, system calls, disk image and WASM interface.
2. **A walking skeleton, the first night:** a minimal "hello world" in C that crosses every layer (own compiler, kernel, circuit and fast emulator, browser).
3. **Teams in parallel**, one per layer. Each advances against GCC or QEMU without waiting for the others.
4. **Continuous integration** of the own stack, and the crutches replaced one by one.
5. Doom, desktop, self-hosting and extras.

## Done means

- `make demo` (or the like) raises the local page, boots the system and lets you play Doom.
- A table generated automatically with the external suites: passed, failed and excluded, with the reason for each exclusion.
- A README with screenshots, architecture and honest limits.

## How to work

**Authorisation.** Full freedom inside this repository: commits, branches, pushes and merges without asking. Outside it, nothing: no other projects, no other machines, no deployments, publications, accounts or spending.

**Orchestration.** The orchestrator decides architecture, contracts, the split of work, integration and arbitration. Subagents implement. Model and effort are matched to each task: the strongest models for architecture, hard pieces and adversarial review; cheaper ones for implementation with a clear contract and tests, and for mechanical work. Every agent must have a deliverable that can be verified. No work is invented to keep busy.

**Parallelism.** Many agents when the pieces are independent and their files disjoint. Whoever writes code works in their own worktree and branch. Merge early and often; `main` always green.

**The machine is the bottleneck.** Everything heavy (compiling, suites, simulations) goes through `tools/heavy <command>`, a queue with limits of memory and threads. Never stop a process you did not start.

**Installations.** Docker images with pinned versions, or user-level installs (rustup). No sudo.

**Quality.** A reviewer other than the author for every important piece. The judge is external wherever one exists. A test is never weakened to make it pass; what fails is told in `STATUS.md`. Results are reproduced with one command.

**Git.** Small commits, one per logical step. Code, commits and technical documents in English. Light CI; the long suites run locally. No secrets or heavy data in git.

**Continuity.** `STATUS.md` up to date: what works (with the command that proves it), what is in progress, what comes next and the known problems; `DECISIONS.md` with the decisions and their reasons. If a session is cut, another must be able to go on with those files alone.

**Autonomy.** Do not wait for answers: when in doubt, choose, write it down and go on. Ask only when something would cross the limits above.
