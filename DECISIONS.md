# Decisions

Newest last. Each entry: what, why.

1. **ISA = RV32IMA + Zicsr + Zifencei + Sstc, M/S/U, Sv32; no C, no F/D, no PMP.** Smallest set that runs a real protected-memory OS; Sstc avoids an M-mode timer shim; soft-float keeps the chip and the lock-step comparison simple.
2. **Time is counted in retired instructions** (`mtime` += 1 per retired instruction; idle time only in WFI). Makes circuit ≡ emulator exactly, interrupts included, and makes Doom demos reproducible. Real-time hosts throttle to `TIMEBASE_HZ` (default 50 MHz).
3. **QEMU-`virt`-compatible placement of UART/CLINT/PLIC/finisher/RAM**, own simple MMIO devices elsewhere. QEMU stays usable as an external judge for the kernel; our devices stay trivial to build as real logic (buffer windows, no DMA, synchronous commands).
4. **A/D bits fault instead of being updated by hardware**; kernel pre-sets them. Simplest hardware, and equivalent on QEMU.
5. **Our own runtime library under GCC's libcall names; libgcc never linked.** Cannot copy libgcc; the same library then serves GCC-built (bootstrap) and ncc-built code.
6. **`long double` = 64-bit**, banned in our sources. A 128-bit soft-float is work with no user in this system.
7. **Syscall numbers reuse Linux's; `read/write/openat/close/exit/exit_group/brk` are bit-compatible.** Lets `qemu-riscv32` user mode judge compiler+libc output without our kernel. Everything else is our own POSIX-flavoured design (32-bit `off_t`, plain `fork`).
8. **Toolchain stages interoperate through standard formats** (GNU-as-syntax subset, ELF32 relocatables, `ar`), so each stage can be swapped with its GNU counterpart while the others mature. Crutches are tracked in STATUS.md.
9. **N2D-C dialect** (C99, no GNU extensions, no inline asm, no VLAs) for all C, so the system can compile itself.
10. **Constants have one source** (`contracts/n2d.def`) generating the C header and the Rust crate; generated files are committed so the in-system build needs no generator.
11. **WASM interface is a plain C ABI** on `wasm32-unknown-unknown`: no wasm-bindgen, no node, static page.
12. **Fixed point covers** toolchain, libc+rt, kernel, userland, image tools. Host Rust tools are out of scope.
13. **Demo ladder** so there is always something to show: D0 hello through every layer → D1 Doom on the emulator in the browser with a GCC-built stack → D2 own kernel to a shell → D3 everything built by ncc → D4 desktop → D5 self-hosting fixed point. Circuit, TCP/IP, journal and desktop never block `make demo`.
14. **`_Static_assert` removed from N2D-C**: GCC rejects it under `-std=c99 -pedantic -Werror`, which is our extension guard. Runtime edge-case results (canonical NaN, saturating conversions, division by zero) are fixed in SOFTWARE.md §2 so constant folding and librt agree.
15. **`__builtin_offsetof` joins the dialect** (with `__builtin_va_*`): the null-pointer `offsetof` is not a constant expression under GCC `-pedantic`. ncc implements it; libc's `<stddef.h>` uses it.
