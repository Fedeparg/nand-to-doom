# Contract: software stack (v1)

Normative for the compiler (`cc/`), the C library and runtime (`libc/`), the kernel (`kernel/`, `fs/`, `net/`),
userland (`user/`, `desktop/`, `ports/`) and the emulator's user mode. Numbers are in `contracts/n2d.def`;
C structures and flag values are in `include/n2d/abi.h`.

## 1. The C we write: "N2D-C"

Everything in C in this repo must be compilable by **our own compiler** (the system rebuilds itself
inside itself), and during bootstrap also by GCC. Therefore all C sources obey:

- ISO **C99** (no `_Static_assert`: GCC `-std=c99 -pedantic` rejects it; use a negative-size typedef array). Allowed: designated initialisers, compound literals, bit-fields, `//` comments, mixed declarations, flexible array members, `inline` (treated as `static inline`: always write `static inline`).
- **Not allowed**: VLAs and `alloca`, `_Complex`, `long double`, `_Atomic`/threads, any GNU extension (`__attribute__`, statement expressions, `typeof`, case ranges, computed goto, nested functions, zero-length arrays, `#include_next`, `__builtin_*`), inline assembly, K&R definitions, trigraphs/digraphs, wide strings outside libc.
- Variadics only through `<stdarg.h>` from our libc. The only compiler builtins in the dialect are the `__builtin_va_*` family and `__builtin_offsetof(type, member)` (behind `<stddef.h>`'s `offsetof`, so it is an integer constant expression on both compilers).
- Machine-level code (CSR access, context switch, `_start`, `setjmp`) lives in separate **`.S` files**: GNU-as syntax subset, preprocessed by the C preprocessor. Only standard mnemonics and pseudo-instructions from the RISC-V assembly manual; directives limited to `.text .data .bss .rodata .section .globl .global .local .align .balign .p2align .byte .half .word .long .quad .ascii .asciz .string .zero .space .skip .equ .set .type .size .comm .weak`; local labels `1:`/`1b`/`1f`; `%hi %lo %pcrel_hi %pcrel_lo`; `la li mv call tail ret j` etc.
- Code must not assume host sizes: the compiler itself runs both on x86-64 (LP64) and on the target (ILP32). Use `<stdint.h>` types for anything with a fixed width.
- GCC builds use `-std=c99 -pedantic -Wall -Wextra -Werror` (plus `-ffreestanding -nostdlib -nostdinc` for target code) so that extensions cannot creep in.

## 2. Target ABI

- RISC-V psABI **ILP32** (soft-float): `int`/`long`/pointers 32-bit, `long long` 64-bit, `char` **unsigned**, `size_t` = `unsigned int`, `wchar_t` = `int`, IEEE-754 `float`/`double`. Stack 16-byte aligned, grows down. Standard register roles and calling convention (aggregates ≤ 8 bytes in registers, larger by reference, hidden return pointer in `a0`, variadic 64-bit arguments in aligned register pairs).
- **Deviation**: `long double` is 64-bit (same as `double`). It is banned from our sources; test-suite cases that need a 128-bit `long double` are excluded with that reason.
- `-march=rv32ima_zicsr_zifencei -mabi=ilp32` is the equivalent GCC configuration. No `gp` relaxation (`-mno-relax`; `gp` is unused), no TLS, no PIC, no dynamic linking.
- **Runtime support library** (`libc/rt`, ours; libgcc is never linked): 64-bit integer helpers and soft-float, under the names GCC emits calls to, so the same library serves GCC-built and ncc-built code: `__muldi3 __divdi3 __udivdi3 __moddi3 __umoddi3 __ashldi3 __lshrdi3 __ashrdi3 __clzsi2 __ctzsi2 __popcountsi2 __bswapsi2 __bswapdi2 __clzdi2 __ctzdi2`, `__{add,sub,mul,div}{sf,df}3 __neg{sf,df}2 __{eq,ne,lt,le,gt,ge,unord}{sf,df}2 __extendsfdf2 __truncdfsf2 __fix{sf,df}{si,di} __fixuns{sf,df}{si,di} __float{si,di}{sf,df} __floatun{si,di}{sf,df}`, plus `memcpy memset memmove memcmp` (provided by `libc.a`, not by `librt.a`) which both compilers may call implicitly. Round-to-nearest-even only; no exception flags. NaN results are canonical quiet NaNs (0x7FC00000 / 0x7FF8000000000000); out-of-range float→int conversions saturate as RISC-V FCVT does (NaN gives the maximum); 64-bit division by zero gives an all-ones quotient and the dividend as remainder. The compiler's constant folding must match these.

## 3. Toolchain commands

Built from `cc/` into `build/host/bin` (host, compiled by the host GCC) and later into the disk image (target).

| Tool | Role |
|---|---|
| `ncc` | driver, GCC-like CLI: `-c -S -E -o -I -D -U -O0 -O1 -O2 -g`(accepted, ignored) `-nostdlib -nostdinc -static -Wl,… -T`ext via `-Wl,-Ttext=ADDR`; `-fsyntax-only` compiles the C files and drops the result, to see the diagnostics. Headers and libraries come from the sysroot (below) |
| `ncpp` | preprocessor: C text in, preprocessed text with `# line "file"` markers out. Predefines `__riscv __riscv_xlen=32 __ILP32__ __n2d__ __CHAR_UNSIGNED__` (+ `__ASSEMBLER__` for `.S`); no built-in include path (the driver passes `-isystem`); `__DATE__`/`__TIME__` from `SOURCE_DATE_EPOCH` |
| `ncc1` | compiler proper: preprocessed C in, assembly (`.s`, the subset in §1) out |
| `nas` | assembler: `.s` → ELF32 relocatable |
| `nld` | static linker: `.o`/`.a` → ELF32 `ET_EXEC`. No linker scripts. Options: `-o`, `-e SYM`, `-Ttext=ADDR`, `-L`, `-l`, `-static`, `-Map=FILE`. Output order `.text .rodata .data .bss` in page-aligned `PT_LOAD` segments (RX, R, RW); The first segment starts exactly at `-Ttext` (ELF headers are not mapped below it; with GNU ld as a crutch use `-n` and `--defsym` for the symbols it lacks). Defines `__text_start _etext __rodata_start __data_start _edata __bss_start _end __global_pointer$`(=0) |
| `nar` | `ar` archives (System V/GNU format with symbol table) |
| `nnm` | symbols of objects, executables and archives, in the default format of `nm`: `[-A] [-g] [-u] FILE...` |
| `ndis` | disassembler: `ndis FILE`; `ndis -dr FILE...` also shows the relocations, as `objdump -dr` (this is what `TC_OBJDUMP` is with our toolchain); `-s` prints assembly that `nas` turns into the same words, `-c` a canonical dump for comparing objects |

**Sysroot.** What our toolchain builds for the machine goes to `build/target-n2d` (`TDIR` in `mk/toolchain.mk`; `build/target` with
`TOOLCHAIN=gnu`): `include/`, `lib/{crt0.o,libc.a,libm.a,librt.a}`, objects, kernel, ROM and `root/`. It is also the default sysroot of `ncc`, which looks in its
`include/` and `lib/`; `NCC_SYSROOT` names another, and an `ncc` installed in `/bin` uses `/usr`.

**What C leaves open.** Where C99 and the psABI do not decide, RISC-V GCC 14.2 (with the flags of §2 and `-funsigned-char`) is the reference, so that objects
of both compilers can be mixed: the layout of records with bit-fields, also under `packed`, `aligned` and `#pragma pack`, the type of an expression whose
value is a bit-field, and how long the memory from `alloca` lives (to the end of the function). `ncc` accepts these extensions for the test suites; §1
still bans them from our sources. Known differences: a packed bit-field that touches nine bytes is refused; `sizeof (s.u = 1)` is that of the declared type;
`alloca` after a variable length array of the same block is freed with that array (`docs/reviews/compiler.md`, findings 10 to 16).

Object files are standard ELF32 little-endian `EM_RISCV` with standard relocations (`R_RISCV_32, BRANCH, JAL, CALL, CALL_PLT, PCREL_HI20, PCREL_LO12_I, PCREL_LO12_S, HI20, LO12_I, LO12_S, ADD32, SUB32, RELAX`(ignored)), so that during bootstrap any stage can be swapped for the GNU equivalent (**crutch**) — `make TOOLCHAIN=gnu|n2d`, and finer: `CC1=`, `AS=`, `LD=`. Every crutch in use is listed in `STATUS.md`.

## 4. Executables and process start

- ELF32 `ET_EXEC`, static, `e_machine = EM_RISCV`, entry `_start`. User programs are linked at `N2D_USER_TEXT_BASE` (0x10000). The kernel is linked at `N2D_RAM_BASE` (physical = link address for its M-mode entry stub).
- User virtual address space: 0x1000 … 0x7FFF_FFFF; page 0 unmapped; initial stack top `N2D_USER_STACK_TOP`.
- At `_start`: `sp` points to `argc`, then `argv[0..argc-1]`, `NULL`, `envp[..]`, `NULL` (words), 16-byte aligned; all other registers undefined. (Same shape as Linux, so static binaries also start under `qemu-riscv32`.)
- `#!` scripts are handled by the kernel's `execve`.

## 5. System calls

- `ecall` from U mode: number in `a7`, arguments `a0..a5`, result in `a0`; errors are returned as `-errno` (values −4095…−1). Other registers preserved.
- Numbers: `SYS_*` in `contracts/n2d.def`. They reuse Linux asm-generic numbers where a call of the same name exists.
  **Bit-compatible with Linux rv32** (so plain test programs run under `qemu-riscv32` user mode, an independent judge for compiler + libc): `read write openat close exit exit_group brk` with Linux flag/errno values. Everything else is our own definition even when the number coincides.
- Semantics are POSIX where POSIX defines the call. Specifics:
  - `off_t` is 32-bit: `lseek(fd, off, whence)`, `ftruncate(fd, len)`, `mmap(addr, len, prot, flags, fd, off)` (anonymous private, and shared mappings of `/dev/fb0`).
  - `time_t` is 64-bit; `struct timespec` as in `abi.h`. `clock_gettime(CLOCK_REALTIME | CLOCK_MONOTONIC)`; monotonic time is `mtime / TIMEBASE_HZ`.
  - `fork()` (no arguments), `execve(path, argv, envp)`, `wait4(pid, *status, options, NULL)`, `exit_group` ≡ `exit` (no threads in v1).
  - `poll(fds, nfds, timeout_ms)` with `struct pollfd` as in `abi.h`.
  - `sigaction`/`sigprocmask`/`kill`/`sigreturn` with the simplified structures in `abi.h`; signals 1–31, Linux numbering.
  - `getdents64` returns `struct n2d_dirent` records.
  - Sockets: `AF_INET` with `SOCK_STREAM`/`SOCK_DGRAM`, `struct sockaddr_in` in network byte order.
  - `shm_create(bytes)`, `openpty(fds, size)` and `AF_LOCAL` sockets (with descriptor passing) serve the window system; see `kernel/docs/VFS.md`.
  - `reboot(how)`: 0 = power off (test finisher OK), 1 = reset.
  - `linkat(olddirfd, old, newdirfd, new, 0)`: POSIX hard link; directories give `EPERM`.
  - `fchmodat(dirfd, path, mode, 0)`: permission bits (07777); there is one user, so only the execute bits are enforced.
  - `utimensat(dirfd, path, times[2], 0)`: as POSIX with `UTIME_NOW`/`UTIME_OMIT`; a NULL path means the file `dirfd`; whole seconds are kept, and ramfs keeps one time.
  - `statfs(path, struct n2d_statfs *)`: block size, total and free blocks, total and free inodes, longest name.
  - `procinfo(index, struct n2d_procinfo *)`: the index-th process (pid, ppid, state, name, resident pages, CPU ticks); `ESRCH` past the end.
- **Device files**: `/dev/console` (tty; `N2D_IOC_TTY_*`), `/dev/null`, `/dev/zero`, `/dev/random`, `/dev/fb0` (`mmap` + `N2D_IOC_FB_*`), `/dev/input` (`read` returns whole 4-byte event words as in MACHINE.md; honours `O_NONBLOCK` and `poll`), `/dev/audio` (`write` of s16 stereo frames, blocks when the FIFO is full; `N2D_IOC_AUDIO_*`), `/dev/disk0` (raw), `/dev/net` (network configuration and `wait`/`ping`/`resolve`/`static` commands; see `net/docs/N2NET.md`).
- ioctl argument layouts, the `/dev/kstat` test hook, `getcwd`'s return value (length including the NUL) and signal/`EINTR` behaviour are specified in `kernel/docs/VFS.md`; libc and ports follow that document. There are no process groups in v1: `^C` signals every process whose controlling terminal it was typed on, except pid 1 (`/dev/tty` opens that terminal).
- The initrd archive is linked into the kernel image (the boot header has no initrd field).
- New calls or ioctls (for instance what the window system needs for shared memory) are added by proposing a change to `contracts/n2d.def` + `abi.h`.

## 6. Disk image

512-byte sectors. Sector 0 is the boot header (little-endian):

| Offset | Field |
|---|---|
| 0 | magic, 8 bytes: `N2DDISK1` |
| 8 | `u32 kernel_sector` (default 8) |
| 12 | `u32 kernel_bytes` — size of the kernel ELF file stored contiguously from `kernel_sector` |
| 16 | `u32 fs_sector` (default 16384, i.e. 8 MiB) |
| 20 | `u32 fs_sectors` |
| 24 | `u32 flags` (0) |

The file system occupies `[fs_sector, fs_sector + fs_sectors)`. Its on-disk format (journaled, ours) is specified by the
file-system team in `docs/contracts/FS.md`; `mkfs`/`fsck` are written in N2D-C in `fs/` so they run on the host and inside the system.
Standard tree: `/bin /dev /etc /home /tmp /usr/include /usr/lib /usr/src` (the system's own source, for self-hosting).

## 7. Emulator user mode (test vehicle)

`n2d-emu --user prog.elf [args]` runs a static user ELF directly, with the emulator servicing the
Linux-compatible subset of §5 (`read write openat close exit exit_group brk`, plus `lseek fstat` minimal) against host files.
It exists so compiler/libc suites (c-torture, c-testsuite, Csmith) do not need a kernel; `qemu-riscv32` runs the same binaries as the independent judge.

## 8. Self-hosting scope ("final boss")

Inside the running system, `ncc` (itself built by `ncc`) rebuilds from `/usr/src`: the toolchain, libc + rt, the
kernel, userland and the disk image tools. Fixed point = generation N and N+1 of every one of those binaries are byte-identical.
Host-side Rust tools (HDL, simulators, emulator) are out of scope of the fixed point.
