# Adversarial review of `kernel/` and `rom/`

Reviewed at `530700f` (kernel, ROM, n2fs and n2net glue; the socket and file
operations of `net/` and `fs/` only as far as system calls reach them). Line
numbers are those of that commit. Every "proven" item has a test that failed
before the fix and passes after it; the tests are in `user/mini/ktest.c`,
`user/mini/ttytest.c` and `tests/kernel/run.py`.

No way was found to read or write kernel memory from user mode, to run user code
in S-mode, or to panic the kernel by system calls on default hardware (other than
the deliberate `/dev/kstat` hook).

## Findings

| # | Severity | Where | What | Proof | Status |
|---|---|---|---|---|---|
| 1 | medium | `kernel/vm.c:128` | Private read-only mappings were not charged, yet the first read of a page takes one. Reading a big `PROT_READ` mapping ate memory promised to others, who then died "out of memory" on memory that `mmap` had granted, against MEMORY.md | `commit_readonly` | fixed |
| 2 | medium | `kernel/file.c:305`, `kernel/ramfs.c:112`, `kernel/n2net_glue.c:43` | Pipe buffers, ramfs names and network buffers ignored the promises, with the same effect: `pipe()`, empty files or datagrams in a loop kill innocent processes | `commit_pipes`, `commit_files`, `commit_datagrams` | fixed |
| 3 | medium | `kernel/vm.c:111` | Page tables were taken at the first touch and not accounted: a page in each of many 4 MiB regions needs one table per page | `commit_tables` | fixed: `charge` allocates them |
| 4 | medium | `kernel/memdev.c:18,24`, `kernel/console.c:185`, `kernel/n2ddev.c:66` | One huge `getrandom`, or read or write of `/dev/zero`, `/dev/random`, the console or `/dev/disk0`, ran to its end with interrupts off: seconds for 16 MiB, without input, timers, other processes or a way to kill it | `long_calls` (getrandom, `/dev/zero`) | fixed: `breathe()` in those loops |
| 5 | low | `kernel/vm.c:302` | `mmap(PROT_NONE, MAP_SHARED)` was readable: a leaf PTE without R, W, X would be a pointer, so R was set | `prot_none` | fixed: no PTEs |
| 6 | low | `rom/rom.c:78` | A segment starting in the top 64 KiB of RAM passed the size check through an underflow, and overwrote the ROM's stack | `n2d-rom-damaged-stack` | fixed |
| 7 | low | `rom/rom.c:78,87` | A misaligned entry was jumped to; a bad program header after good ones was noticed when the fallback kernel in RAM had already been overwritten | `n2d-rom-damaged-entry`, `-stack` | fixed: checks first, then loads |
| 8 | low | `kernel/main.c:103` | With more than 1 GiB of RAM the identity map ran into the device window and the kernel stacks: `n2d-emu --ram 2047` panicked at boot | by hand with 2047 MiB; `n2d-ram-1088` checks the limit | fixed: the rest is ignored |
| 9 | low | `kernel/proc.c:104` | SIGSTOP and SIGCONT made `read`, `poll`, `nanosleep`... fail with `EINTR` in a process without handlers; VFS.md promises that only for handled signals | `stop_blocked` (with and without time to stop) | fixed |
| 10 | low | `kernel/console.c:69` | When the queue of typed lines was full, the end of a line was lost and its beginning was joined with a later line: a pasted script could run a command nobody wrote | `tty`, step `flood` | fixed: whole lines are dropped |
| 11 | low | `kernel/vfs.c:645` | `fsync` on `/dev/disk0` returned 0 without a flush | by reading only; nothing in the system shows flushes | fixed, no test |
| 12 | low | `kernel/vm.c:282` | Descriptors of `PROT_NONE` mappings ignored the promises (32 bytes each) | by reading; a test took 20 s of machine time without exceeding the reserve | fixed, no test |
| 13 | info | `kernel/memdev.c:73` | Any process can halt the machine through `/dev/kstat` | `run.py --panic` uses it | not changed, see below |

### Gating the `/dev/kstat` hook

`reboot()` is open to every process, so there is no privilege to protect yet; the
risk is an accident. Proposal: compile the write side only with `KSTAT_CRASH`,
which `kernel/Makefile` defines for one more kernel, `kernel-crash.elf`, used by
`run.py --panic`; elsewhere a write gives `EINVAL`. The counters should stay
readable: `ktest`, the fuzzer and `top`-like tools need them. Not done here since
it changes the set of kernels that other teams build.

## The fuzzer

`user/mini/fuzz.c`, `fuzz SEED ROUNDS [DIR [stats]]`. Four processes per round,
and their children, share descriptors, a directory, memory and signals. Arguments
are mostly plausible (right kind of descriptor, pointers near page ends, into
text, kernel and device ranges) so that calls get past the first check; the mix
includes forged `sigreturn` frames, impossible stack pointers, damaged ELF files,
odd `#!` lines, loopback connections, `/dev/net` commands and the framebuffer. At
the end it checks for leftover processes and lost pages. It never reboots, writes
to `/dev/kstat`, or opens `/dev/disk0`.

`make -C kernel check` runs seed 1 on QEMU (10 rounds) and on the emulator with
the files on n2fs and `fsck` afterwards (40 rounds); `make -C kernel test` adds
250 rounds on QEMU. Beyond that, one run of 1200 rounds (1.04 million calls,
ramfs) and one of 800 (0.64 million, n2fs, clean `fsck`) on the emulator ended
without a panic or a lost page.

It found no kernel bug; all findings above come from reading. To see that it can,
two bugs were put in on purpose: `copy_to_user` without its range check panics,
and `accept` losing a file on `EFAULT` shows as lost pages. The choices follow
from the seed, but how the processes interleave depends on the machine's timing.

## Checked and found sound

- Trap entry and exit: `sscratch` protocol, `sstatus` rebuilt on every return
  (SPP and SUM cannot leak), interrupts only from user mode and the idle loop,
  `sepc + 4` only for `ecall`, detection of kernel stack overflow.
- `sigreturn` restores only x1–x31, the pc and the signal mask (KILL and STOP
  stay unblockable); a pc in kernel space faults in user mode.
- User pointers: `user_range_ok` handles wrap-around, ranges into kernel and
  device space, and unterminated strings; faults in copies are repaired;
  structures are copied once before they are checked; nothing uninitialised is
  copied out.
- Copy-on-write counts and TLB flushes in `fork` (its failure path too), `munmap`
  in the middle of an area, `brk` shrinking and growing, stack growth. New test
  `cow_parent_first`: no test had the parent write before another process ran. (It
  passes without the flush in `vm_fork` as well, since `kstack_alloc` has just
  flushed everything; the flush is still right to have.)
- Lost wake-ups: the kernel is not preemptible and every sleeper re-tests its
  condition.
- ELF loader: ranges, wrap-around, overlaps, `memsz < filesz`, huge `memsz`,
  argument size limits.
- Reference counts of files and inodes on the error paths of `pipe2`, `accept`,
  `openat`, `renameat`, `unlinkat`; the n2fs glue's `hold`/`release` pairs;
  unlinking more open files than n2fs has orphan slots gives `ENFILE` before
  anything is changed.
- Socket calls: lengths, addresses, the copy after a sleep, `EMSGSIZE`.

## Remaining risks

- Reading or writing one large *file* is still one uninterruptible operation,
  bounded by the file size: file systems must not sleep (`vfs.c`).
- Punching holes into a mapping allocates a descriptor from the reserve, so that
  `munmap` works when memory is short.
- `MAP_FIXED` removes what was there before a possible `ENOMEM`. POSIX allows it.
- Writing to `/dev/disk0` while its file system is mounted corrupts it.
- A disk damaged on purpose was not tried against the mounted file system.
- Real hardware: interrupt timing and the UART at its real speed were not tested.
