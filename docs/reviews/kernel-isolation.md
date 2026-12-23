# Isolation review of `kernel/`

Second review, after `docs/reviews/kernel.md`. Reviewed at `3f9617c`; line
numbers are those of that commit. The question was narrower than the first
time: can a process without privileges read or write kernel memory or another
process's memory, run code in S-mode, or take the machine down?

**Memory and privilege: no way found.** Nothing below lets a process read or
write memory that is not its own, or execute in S-mode.

**Taking the machine down: yes, in one way, now closed.** Two ordinary programs
writing to the same pipe, pty or local connection could hang the whole machine
(finding 1). This is also what made the system-call fuzzer hang now and then.
The other findings are a deliberate crash hook that every process could reach,
and four places where the kernel took memory that it had promised to somebody
else.

Every "proven" item has a test that failed before the fix and passes after it,
in `user/mini/ktest.c` or `tests/kernel/run.py`. The tests of findings 3 to 5
promise all memory to the process and then count free pages around the
operation: with nothing available, fewer than 16 may go (`a0fcbb8`; their first
form also wrote to all the promised memory, 3 s of machine time for the four,
now 0.14 s). The numbers in the table are from a kernel with the fixes of 3 to 5
taken out again and the tests as they are now.

## Findings

| # | Severity | Where | What | Proof | Status |
|---|---|---|---|---|---|
| 1 | high | `kernel/file.c:241`, `kernel/local.c:225`, `kernel/pty.c:67`; `kernel/proc.c:62` | A writer that finds the buffer full woke everybody on the buffer's channel before sleeping, also when it had written nothing. Two writers on one pipe or pty, or one in each direction of an `AF_LOCAL` connection, woke each other for ever without leaving the kernel. Interrupts are off there and `schedule()` looked for them only when idle: no clock, no console, no `^C`. The machine is dead until reset | `writers_sleep` hangs the emulator (25 s limit, nothing after `TAP version 13`); `fuzz 100 10` on QEMU stops at `# seed 106` | fixed: `98bccea` (the cause), `5b786e2` (interrupts on every `schedule()`) |
| 2 | medium | `kernel/memdev.c:72` | `echo panic > /dev/kstat` halts the machine from any process (the first review's item 13) | shell case `echo panic > /dev/kstat; echo refused` in `run.py --shell`; `--panic` relied on the old behaviour | fixed: `b62d600`, see below |
| 3 | medium | `kernel/ramfs.c:219` | One byte written at offset 2 GiB − 1 MiB of a ramfs file allocates a 2 MiB table of page pointers, without the check that the page itself gets. With all memory promised to processes, four such writes take 2048 pages of the promise; the process that then uses what `mmap` granted it is killed "out of memory" (seen: status 9). For pid 1 that is `panic("init is out of memory")` | `commit_far`: one such write takes 512 pages with none available | fixed: `0215d75` |
| 4 | medium | `kernel/ramfs.c:272`, `kernel/ramfs.c:170` | `linkat`, and `renameat` to a longer name, allocate directory entries without that check: by the sizes of the entries, 9900 links take about 310 pages with nothing available and 500 renames about 45. Same consequence as 3 once the amount passes the 128 pages of reserve and the slack; MEMORY.md says names come only from memory that is not promised | `commit_links`, `commit_rename`: 400 names of 245 characters take 50 and 48 pages with none available | fixed: `0215d75`, `7677a09` |
| 5 | low | `kernel/vm.c:380` | `munmap` in the middle of an area allocates the record of the second half unchecked. The first review left that to the reserve on purpose, so that `munmap` works when memory is short; but a `PROT_NONE` area costs nothing else and can be cut into half as many pieces as it has pages: about 60 pages for 8000 holes, 4 MiB for a 1 GiB area cut at every other page. Slow to reach (every call walks the list of areas), not bounded by the reserve | `commit_holes`: 4000 holes take 31 pages with none available | fixed: `9fd1c75`. A charged area still pays with what it gives back, so `munmap` of ordinary memory never fails for this reason |
| 6 | test | `user/mini/ttytest.c:57` | Not a kernel fault: the `tty` test printed `READY intr` and then called `read`; a `^C` typed in between ran the handler first, and the read then waited for ever (`FAIL tty ... exit timeout`, last output `READY intr`, `^C`) | old program, QEMU and runner on one CPU: 5 of 12 runs hang; new: 12 of 12 pass | fixed: `20237ad`, see below |

### 1: the hang

The kernel is not preemptible and runs with interrupts disabled; that is its
locking. Interrupts were handled in three places: on a trap from user mode, in
`breathe()`, and in the idle loop of `schedule()`. A process that sleeps and is
woken again without ever returning to user mode passes none of them as long as
somebody else is runnable.

`pipe_write` (the same in `local_write` and `slave_write`), with the buffer full:

    if (done) pipe_changed(p);      /* wakeup(p) + poll_notify() */
    r = sleep_on(p);

Readers and writers of a pipe sleep on the same channel. Writer A has written
part of its data and sleeps. Writer W fills the room a reader made, finds the
pipe full, wakes A and sleeps. A wakes, finds the pipe full, has `done != 0`,
wakes W and sleeps. Neither makes progress, neither returns to user mode, the
run queue is never empty. `local_write` did it without even the `if (done)`.

What was run, on QEMU unless noted:

| kernel | `ktest writers_sleep` (emulator) | `fuzz 100 10` | `fuzz 1 10` |
|---|---|---|---|
| `3f9617c` | hangs | hangs at seed 106 | passes |
| + `schedule()` polls interrupts | `not ok` at once, machine alive | passes | – |
| + writers notify only after writing | passes | passes | passes |
| both | passes | passes | passes |

`fuzz 1 10` did not hang here on the unfixed kernel. The fuzzer's choices follow
from the seed, but how its processes interleave follows from timing: five runs
of `fuzz 1 10` made between 6308 and 8780 calls. So the same seed hangs on one
run and not on the next, which fits the reports. The timeout of seed 9 on the
emulator was not reproduced; nothing but this loop was found that could explain
it.

The fix has two parts on purpose. `98bccea` removes the cause: a writer tells
the others only what is new since it last told them. `5b786e2` makes this kind
of mistake survivable: `schedule()` looks for interrupts on every call, so two
processes chasing each other in the kernel cost CPU time but the clock runs,
`^C` works and timeouts expire. Handlers already ran in `schedule()` whenever
the run queue was empty, with the caller asleep, stopped or a zombie; the only
new situation is a caller that yields and is on the run queue. No handler looks
at the current process except `sched_tick`, which ignores one that is not
running. The n2fs write-back timer stays safe because the file-system library
never sleeps or yields.

All other `sleep_on` sites were read for the same pattern (a notification
before sleeping without progress, on a channel that the sleepers share):
`pipe_read`, `poll`, `local_accept`, `local_read`, `input_read`, `audio_write`,
`talk_read`, `tty_read`, `master_read`, `master_write`, `wait4`, and the socket
calls (a TCP send that finds no room returns before it sends anything, so it
wakes nobody). None has it.

### 2: the crash hook

Decision: the first review's proposal, as a link-time choice instead of a
macro, like `n2fs_glue.c` / `n2fs_none.c`. `kernel/crash/crash.c` holds the
three deliberate crashes and is linked only into `kernel-crash.elf` (the shell
initrd); every other kernel links `crash_none.c`, where the request is
`EINVAL`. The counters stay readable everywhere. `run.py --panic` boots
`kernel-crash.elf`; `run.py --shell` checks that `kernel.elf` refuses.
`make -C kernel all` builds the fourth kernel; nothing else uses it.

A mistake of this review, corrected in `eb9790d`: `b62d600` put `crash.c` next
to `crash_none.c`, and `mk/world.mk`, which builds the kernel from every C file
in `kernel/`, compiled both; from `b62d600` to `eb9790d` the kernel of
`make world` does not link (`duplicate symbol crash_request`). `make -C kernel
check` does not build that kernel and stayed green. In its own directory the
file is out of that build's reach, and the system that rebuilds itself gets the
kernel that refuses.

There is still no privilege in this system (`reboot()` is open to all, see "One
user"), so this removes an accident and a habit, not an attack.

### 6: the `tty` timeout

`tty_input` sends SIGINT the moment the character arrives. If that is before
`read` is entered, the handler runs and `read` then finds nothing: no restart,
no `EINTR`, as POSIX has it. The kernel paths around it were read for a lost
signal and none was found: a signal that becomes pending in kernel mode is seen
by `do_sleep` before it sleeps, and one that arrives later finds the process on
the sleepers' list and takes it off (`sleep_interrupt`), whether the handler runs
from the idle loop, from another process's trap or from the new poll in
`schedule()`.

The window is a few thousand guest instructions, but QEMU loses the CPU exactly
there on a busy host: writing the line to its output pipe wakes the runner.
`build/`-only experiment (not kept): the `intr` step repeated with QEMU and the
runner bound to one CPU.

| `ttytest` | free | one CPU |
|---|---|---|
| old | 6 of 6 pass | 5 of 12 hang after `^C`; a second `^C` then ends the read: `not ok - interrupt (-4)`, that is `EINTR` with the handler run twice |
| new | 4 of 4 pass | 12 of 12 pass |

The new program lets a child print `READY intr` once the parent is asleep in
`read` (`procinfo`). The assertion is unchanged: `EINTR`, handler run once.

## Suspicions: not proven, not changed

- **`vm_fork` copies area records unchecked** (`kernel/vm.c:236`), like finding 5.
  For any ordinary process this is harmless: areas are copied in address order
  and the stack, which is last and charged, fails the fork if nothing is
  available by then. A process that has unmapped its own stack (running on
  another mapping) and has many `PROT_NONE` areas above its last charged one
  gets past that. Needs a hand-built program to show; one line would close it:
  `n = vm_available() ? kmalloc(sizeof *n) : NULL`.
- **Calls that run long with interrupts off**, bounded by the size of memory or
  of the address space, in the spirit of the first review's item 4:
  `mmap(MAP_SHARED|MAP_ANONYMOUS)` zeroes up to all free memory in one call
  (`vm.c:326`); a private file mapping reads the whole range in one call
  (`syscall.c:100`); every `mmap`, `munmap` walks the whole list of areas and
  every ramfs lookup the whole directory with a `str_len` per entry
  (`ramfs.c:81`), so a process with 100 000 areas or entries makes each of its
  own calls take milliseconds. Not measured.
- **`vm_pin`** (`vm.c:509`) adds the page offset to the result of `pa_alias`
  without checking it for NULL. Unreachable today: the only device pages a
  process can map are the framebuffer's, which have an alias.
- **Seed 9 on the emulator** (60 s limit, once, reported by others): not
  reproduced, see finding 1.

## Checked and found sound

Beyond what the first review lists:

- `sstatus`: rebuilt as `SPIE` only on every return to user mode; a forked child
  copies a trap frame that was saved from user mode. SUM is set only inside
  `uaccess.S`. No kernel PTE has U; RAM is mapped without X outside the kernel
  text; user PTEs are created with A, and D when writable.
- The causes delegated to S-mode (`medeleg = 0xb1ff`) are exactly those
  `user_trap` handles, so `panic("unexpected trap from user mode")` cannot be
  reached from a program.
- `vm_fault`: the area's rights are checked before anything is mapped; stack
  growth only when the nearest area above is the stack and within 8 MiB; a COW
  page is copied unless the faulting process is its last owner. `vm_pin` refuses
  what the area does not allow, so the kernel cannot be made to write through a
  read-only or shared read-only mapping. `MAP_FIXED` cannot reach the stack
  region or above `USER_TOP`.
- Framebuffer: `mmap` offset and length are checked against the size of the
  video memory without overflow; `read` and `write` are cut at the current
  mode; `SETMODE` checks both sizes before the device sees them.
- shm, pty, `AF_LOCAL`: page and file reference counts over `close`, `fork`,
  `exit`, hang-up and descriptors still queued in a closed socket;
  `SENDFD` refuses local sockets, so no cycle of files can form; a private
  mapping of shm is refused.
- Signals: KILL and STOP cannot be blocked through `sigaction` masks,
  `sigprocmask` or a forged `sigreturn` frame; pid 1 only gets signals it has a
  handler for; `kill(-1)` spares pid 1 and the caller.
- Releasing an inode releases its parents in a loop, not by recursion: a
  directory tree of any depth cannot overflow the kernel stack.
- Fork takes kernel stack and page-table root unchecked, but always before a
  charge that fails when that went too far; then everything is given back.
- File offsets cannot wrap (`EFBIG`, `lseek` limit); the number of `poll`
  entries is bounded before it is multiplied.
- n2fs glue: the block cache is allocated at mount, names are copied with a
  bound, and the write-back timer cannot run while a call is inside the library.

## Left stale in files this review does not own

- `STATUS.md`, known problems: "`/dev/kstat` lets any process halt the machine"
  is done (finding 2); "the kernel `tty` test intermittently times out at the
  `^C` step" is finding 6.
- `docs/reviews/kernel.md`: item 13 and its section "Gating the `/dev/kstat`
  hook" are implemented; the remaining risk "punching holes ... allocates a
  descriptor from the reserve" now holds only for areas that have a promise to
  give back (finding 5); "interrupts only from user mode and the idle loop" is
  now: and wherever the kernel calls `schedule()` (finding 1).
- `docs/contracts/SOFTWARE.md` refers to the `/dev/kstat` test hook of `VFS.md`:
  it exists in `kernel-crash.elf` only.

## One user: what is not a boundary

There are no user ids. By design any process may `reboot()`, signal any other
process but pid 1, read and write `/dev/disk0` under the mounted file system,
draw on the framebuffer, and use up what is shared: 127 process slots, 1024 open
files, memory, disk. A fork bomb or a memory hog stops others from starting, but
no longer kills them (the commit accounting) and does not stop the clock. If
privileges are ever added, these are the places.

## Not covered

- `fs/` and `net/` below their system-call entry points: on-disk structures and
  packets made by an adversary are the other reviews' subject.
- Long fuzzing. By the resource rule only `fuzz 1 10` and `fuzz 100 10` were
  run, a handful of times each.
- `make -C kernel test`: the full in-system suite and the `-O0` kernels were not
  run, so `writers_sleep` (which waits up to 3 s for its writers to sleep) and
  the new step of `ttytest` have never run at `-O0`.
- The kernel built with the project's own compiler: `mk/world.mk` compiles and
  links it with these changes, but it was not booted. The gate-level and
  lock-step simulations, real hardware timing.
- The emulator binary used was the one of the main checkout, not rebuilt.
- `rom/`, `initrd.c`, `string.S`, `varargs.S`: not re-read.
- Timing side channels between processes.
