# Kernel memory and execution model

## Address space (Sv32, one page table per process)

| Virtual | Physical | What |
|---|---|---|
| `0000_1000 – 7FFF_FFFF` | pages | user: image at `0001_0000`, heap (brk) above it growing up, mmap areas from `7F7E_F000` down, stack ending at `7FFF_F000` growing on demand to 8 MiB |
| `8000_0000 – 8000_0000+RAM` | same | RAM, identity mapped (up to 1 GiB; more is ignored). 4 MiB global superpages, except the regions holding the kernel image, which use 4 KiB pages: `.text` R-X, `.rodata` R--, the rest RW- |
| `C000_0000` | `0000_0000` | test finisher (4 MiB superpage, RW) |
| `CC00_0000` | `0C00_0000` | PLIC up to context 1 |
| `D000_0000` | `1000_0000` | UART and the N2D device registers. In general: device VA = PA + `C000_0000` |
| `E000_0000` | `5000_0000` | framebuffer pixels (only if the machine has one) |
| `F000_0000 – F03F_FFFF` | pages | kernel stacks: 128 slots of 32 KiB = 16 KiB guard + 16 KiB stack |

The kernel is linked and loaded at `8000_0000` (link address = physical address), so the M-mode stub, the code that
turns paging on and everything after it run at the same addresses. The upper half of the root table is copied into
every process at creation and never changes afterwards (the single kernel-stack leaf table is shared).

`entry.S` runs in M mode: clears `.bss`, probes `SYSINFO.MAGIC`, delegates all exceptions and S interrupts, enables
Sstc, and drops to S mode for good. A trap that still reaches M mode prints `mcause mepc mtval` and halts with code 102.

## Physical memory

Buddy allocator (`page.c`, blocks of 2^0 – 2^11 pages) with a reference count per block; `kmalloc` has size classes
16 – 2048 bytes inside single pages and passes larger requests on to the buddy allocator.

- **Demand zero**: private areas get pages at the first touch. **Copy on write**: `fork` shares pages read-only with the
  software bit `PTE_COW`; the last owner gets write permission back without copying.
- **Commit accounting**: every accessible private page is charged when it is mapped, and
  what the kernel allocates on behalf of a process (pipe buffers, ramfs contents and names, network buffers) comes only from
  memory that is not promised. `mmap`, `brk` and `fork` fail with
  `ENOMEM` (brk: unchanged break) instead of a process dying later. The stack is charged as it grows.
  Unmapping the middle of an area needs a record for the second half: a charged area pays for it with what it gives
  back, so that works when memory is short; in an area without a promise (no access, shared, device) it then fails
  with `ENOMEM`.
- `MAP_SHARED|MAP_ANONYMOUS` works between a process and its descendants (pages are allocated at once).
- All leaf PTEs are created with A set, and D set when writable, as MACHINE.md requires.

## Execution model

One hart, and the **kernel is not preemptible: it runs with interrupts disabled**. User mode is preempted by the timer
(10 ms slices, round robin). Kernel code is therefore atomic except where it calls `sleep_on`, `sleep_until`,
`sleep_uninterruptible`, `yield` or `schedule`: no locks anywhere. File systems and interrupt handlers must not sleep.

Interrupts that arrive in kernel mode wait until `schedule()` or `breathe()` looks for them with `irq_poll()`, or until
the return to user mode: processes that only sleep and wake each other cannot keep them out. With nothing to run,
`schedule()` idles in place: `wfi`, then `irq_poll()`. The kernel is tickless: `stimecmp` is armed for the next timer
or, only when somebody else is waiting for the CPU, the end of the slice.

User memory is touched only by the functions in `uaccess.S`. A fault inside them is first given to the normal fault
handler (demand zero, COW, stack growth) and otherwise makes the function return `-EFAULT`. File data takes a shorter
path: `vm_pin` resolves the user page and the file system copies straight to its kernel alias.

## Failure codes given to the test finisher

`init` exiting with status *n* ≠ 0: *n* (killed by signal *s*: 64+*s*) · 101 kernel panic · 102 trap to M mode ·
103 kernel stack overflow. `echo panic|fault|overflow > /dev/kstat` provokes the kernel ones on purpose, but only in
`kernel-crash.elf`, the kernel built for the tests of these paths (`crash/crash.c`); in every other kernel the write gives
`EINVAL` (`crash_none.c`).
