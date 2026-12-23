# VFS, device files, sockets

## Plugging in a file system

Implement `struct fsops` (`kernel/vfs.h`), allocate a `struct super` with `ops`, `priv` and `root_ino`, and call
`vfs_mount(path, super)`. `ramfs.c` is the reference implementation, `n2fs_glue.c` the adapter for the disk file system
in `fs/`, and `devfs.c` a minimal read-only one.

Rules:

- **Never sleep.** Every call is atomic because the kernel is not preemptible.
- All buffers are kernel memory. Errors are negative `N2D_E*`.
- Files are identified by `(super, ino)`. The VFS keeps one `struct inode` per identity while it is in use. `load(ip)` fills
  `mode nlink size rdev atime mtime ctime`; `evict(ip)` is the last use, and if `ip->nlink == 0` the storage goes away.
  Between the two the inode must stay readable and writable even after its last name is removed.
- An operation that changes attributes updates the `struct inode`s it was given (`create`: `dir`; `unlink`: `dir` and
  `victim`; `rename`: all four; `write`, `truncate`: `ip`).
- Names arrive validated: 1–255 bytes, no `/`, never `.` or `..`. The VFS resolves `.` and `..` itself (each in-memory
  directory knows its parent and name, which is also how `getcwd` works), and `readdir` must not return them.
- The VFS checks types, emptiness, cycles, mount points, cross-device renames and read-only mounts before calling
  `create`, `unlink` or `rename`. `unlink` also removes (empty) directories. `rename` replaces `victim` if not `NULL`.
- `readdir(dir, &cookie, de)` returns 1 and advances the cookie, or 0 at the end. Cookies start at 0 and must survive
  removal of entries already returned.
- `read` returns fewer bytes than asked only at end of file. `write` past the end grows the file; holes read as zero.
- `sync(sb, ip)`: `ip == NULL` means everything. Missing optional operations give `EPERM` (names) or are skipped (`sync`, `evict`).

At boot (`main.c`): if the disk has a file system with `/bin/init`, it is the root; else the root is a ramfs filled from the
initrd and the disk file system, if there is one, is mounted on `/mnt`.

`link`, `setattr` (permission bits and times, in seconds) and `statfs` are optional: without the first two the calls
give `EPERM`, without the third the block and inode counts are zero. devfs has none of them.

## Device files

Fill a `struct device` (name, mode, `struct fileops`, optional `open` and `size`) and call `device_register` before devfs is
mounted. File operations get user addresses; block with `sleep_on(channel)`, and call `wakeup(channel)` plus `poll_notify()`
from the interrupt handler.

| File | Notes (where SOFTWARE.md leaves it open) |
|---|---|
| `/dev/console` | `TTY_GETMODE`/`SETMODE`: pointer to `u32` flags. `TTY_GETSIZE`: pointer to `u32 {columns, rows}`. Canonical mode: erase ^H/DEL, ^U, ^W, ^D; ^C → SIGINT and ^\ → SIGQUIT. Output always maps `\n` to `\r\n`, also in raw mode |
| `/dev/tty` | the controlling terminal of whoever opens it; `ENXIO` without one |
| `/dev/fb0` | `FB_GETMODE`/`SETMODE`: pointer to `u32 {width, height}`; `PRESENT` takes no argument; also `read`/`write` |
| `/dev/input` | whole events; the kernel queues 1024 |
| `/dev/audio` | `SETRATE`: the rate itself is the argument; `LEVEL` returns the queued frames; `write` wants multiples of 4 bytes |
| `/dev/disk0` | block device, any offset and length; `close` after writing flushes |
| `/dev/kstat` | extension: kernel counters, one `name value` per line. Writing gives `EINVAL`, except in the crash-test kernel (MEMORY.md) |

Without the device, `open` gives `ENODEV`.

**Who gets ^C**: there are no process groups in v1. Every process has at most one *controlling terminal*, inherited by its
children. Opening `/dev/console` makes it that of a process that has none; `TTY_CONTROL` with 1 takes the terminal of the
descriptor, with 0 gives it up (a daemon does this so that ^C on the console does not reach it). The signal goes to every
process whose controlling terminal it was typed on, except pid 1. A shell installs a handler (handlers are reset by `execve`), and starts
background jobs with the signal ignored (ignored signals stay ignored).

## Pseudo-terminals

`openpty(int fds[2], u32 size[2])` creates a terminal (`fds[1]`) whose keyboard and screen are `fds[0]`, the master: what is
written to the master is typed, what programs print (and the echo) is read from it, with `\n` as `\r\n`. The terminal side
behaves like the console, including `TTY_*`. There are no names in `/dev`: the program that shows the terminal forks, and the
child calls `TTY_CONTROL` and duplicates the descriptor to 0, 1 and 2. `TTY_SETSIZE` (either side) sets `{columns, rows}` and
sends `SIGWINCH`, ignored by default. The master reads end of file when no terminal descriptor is left; closing the master
gives `SIGHUP` to the terminal's processes, and then end of file and `EIO`.

## Shared memory

`shm_create(bytes)` (at most 16 MiB) returns a descriptor that owns zeroed pages; `mmap` it with `MAP_SHARED`. Another process
gets at it by inheriting the descriptor or receiving it over a local socket. Mappings stay valid after it is closed; the
pages go away with the last of either. `vm_map_pages` and `fileops.pages` are the kernel side.

## Local sockets

`socket(AF_LOCAL, SOCK_STREAM, 0)`, `bind`, `listen`, `accept`, `connect` with `struct n2d_sockaddr_un`: a byte stream between
two processes (`local.c`), independent of the network stack. Names are not files; a name exists while its listener is open.
`connect` succeeds as soon as somebody listens (16 KiB may be written before `accept`), and is refused when the backlog is
full. `N2D_IOC_SENDFD` queues a descriptor for the other side (8 at most, then `EAGAIN`; not a local socket: `EINVAL`), and
`N2D_IOC_RECVFD` takes the oldest: send the descriptor first, then the bytes that announce it. `poll` reports `POLLHUP` when
the other end is closed; reading then gives what is left and end of file.

## Internet sockets

`socket.c` implements the system calls (descriptors, address and data copies, blocking, `O_NONBLOCK`, `poll`) over
`struct netstack` in `net_if.h`. A stack calls `net_register(&ops)` once at boot; until then every socket call is `-ENOSYS`.

- One `recv` gives a whole datagram, whatever its length, if the program's buffer has room for it (what does not fit is
  lost). It is copied by the page (`ops.peek`), so fragmented kernel memory never stands in the way. A stream gives at
  most a page per call.
- Operations never sleep: they return `-EAGAIN`, and the stack calls `sock_wakeup(s)` when anything about `s` changes.
- `netdev_init(&ops, mac)` starts the Ethernet driver; `ops.rx(frame, len)` runs in interrupt context, `netdev_tx` sends.
- Timers: `timer_start(&t, time_now() + ms_to_ticks(ms))` with a `struct ktimer`; the callback runs in interrupt context
  and may send frames, wake sockets and restart itself.

## System call details not in SOFTWARE.md

- `getcwd` returns the length including the NUL. `sigaction`/`sigprocmask` pass masks as pointers to `u32`.
- `mmap` ignores the address hint without `MAP_FIXED`; private file mappings are read in full; shared ones need a device.
- A signal with a handler interrupts blocking calls with `EINTR` (there is no restart). Being stopped and continued does not. A handled signal can also cut short large reads and writes of `/dev/zero`, `/dev/random`, `/dev/console` and `/dev/disk0`, and `getrandom`: check the count.
- `kill(-1, s)` reaches everything but pid 1 and the caller; `kill(0, s)` is `EINVAL`.
- pid 1 receives only signals it has a handler for. When it exits, the machine halts with its status.
