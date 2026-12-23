# Review of `fs/`, `net/`, `user/` (interim)

## Fixed on this branch, each with a test that failed before
| Sev. | Finding | Test |
|---|---|---|
| HIGH, data loss | `rm -r ../`, `./`, `dir/../` removed the contents (11 below); `//` was refused only as `/` | tools/rm-dots; target rm-root (only run after the fix) |
| HIGH | `cp -r . sub` copied its own output until the path was too long (12) | tools/cp-into-itself |
| MEDIUM | `cp -r d f` with a file `f` reported success and copied nothing | tools/cp-dir-onto-file |
| MEDIUM | `cp -r a/b/ t`, `mv a/b/ t` failed, `cp -r .. t` went to `t/..` (13) | tools/trailing-slashes |
| HIGH, hostile image | directory entry pointing to an ancestor: a rename below it never returned (1) | kernel n2d-fs-hostile |

## Proven, fix written and tried but not on this branch yet
- net 7, 8 and 9: each has a failing simulator test that passes with the fix.
- sh 14; `"${@}"` and `~` after `:` of 15; and, found by comparing with dash: `a=1 b=$a` leaves `b` empty (all assignments are
  expanded before any is made), quotes inside `${x+"$x" c}` and `"${y:-"in"}"` end in the wrong place.
- make, found by comparing with GNU make: a target with neither prerequisites nor recipe (`FORCE:`, `header.h:`) is "No rule to
  make target"; `-e` has no effect.

## Open, small
- An intact journal transaction that names a block outside the file system: fsck calls the image clean, and mount drops it and all
  that follow without a word. Found by an independent checker (written from FS.md, not on this branch yet); only a crafted image does this.
- Not implemented: `umask`, `getopts`, `readonly` in sh; `.DELETE_ON_ERROR` and several `::` rules for one target in make (only the
  last recipe runs, silently).

## Findings from reading (unproven unless listed above)

### fs / VFS
1. HIGH, hostile image: a directory entry that points to an ancestor makes `dir_attach` (`kernel/vfs.c`) build a cycle of
   `parent` links; the loop `for (a = nd; a; a = a->parent)` in `do_rename` then never ends (kernel hang).
   Fix: `dir_attach` walks up from `dir` and returns `-EIO` if it meets `ip`.
2. MEDIUM, hostile image: `n2_dir_next` returns names containing `/` or NUL. fsck rejects them (`name_ok`), the kernel does not.
   With `../../x`, `rm -r` and `cp -r` would leave the tree. Fix: `-EIO` in `n2_dir_next`.
3. MEDIUM: the journal header sector is a single point of failure: bad CRC => mount gives `-EIO`. FS.md assumes atomic sectors,
   so only a cut inside that sector (not simulated) or bit rot does it. Candidate for fsck repair: rebuild it from the
   descriptor at log position 0; if that is invalid, empty log with start_seq above every sequence number found.
4. LOW, hostile image: an entry whose inode has nlink 0: hold + release calls `n2_orphan_drop`, which fails and poisons the
   whole instance, so a mere `ls` does it. Fix: `do_hold` refuses nlink 0 on the first hold.
5. LOW: `n2_ialloc` trusts the inode bitmap; with a clear bit for a live inode it overwrites that inode. Fix: mode != 0 => EIO.
6. LOW: `st_blocks` in `kernel/vfs.c` comes from the size; FS.md section 5 says blocks * 8.

Harness (by reading): test_crash covers every prefix at sector granularity, random subsets of unflushed sectors (dropped, reordered,
torn blocks) and cuts during replay (1 recovery in 300). Not covered: cuts inside a sector. fsck is read-only, except `-r`,
which mounts. test_fuzz does not call `setattr`.

### net
7. MEDIUM: no rate limit on ACKs for unacceptable segments: two desynchronised ends (one injected segment) answer each other for
   ever (ACK storm). `conn_input`, `ack_input`.
8. LOW/MEDIUM: `conn_input` processes the ACK field of segments with any old sequence number (half of the space), so a blind
   attacker only has to guess the ACK. Fix: ignore if more than 65535 behind `rcv_nxt`.
9. LOW/MEDIUM: SYN flood: at most 64 half-open children (memory is bounded), but each stays about 127 s and blocks the listener.
   Idea: with a full queue, evict the oldest SYN_RCVD child that has already retransmitted.
10. LOW: the number of TIME_WAIT orphans has no limit (30 s each). A truncated DNS reply (TC) is reported as "no such name".

### sh and utilities
11. HIGH (data loss): `rm -r ../`, `./`, `dir/../`, `//`: `path_base` returns the whole path when it ends in `/`, so the refusal of
    `.` and `..` does not match and the contents are removed.
12. MEDIUM/HIGH: `cp -r . sub` recurses without end: the "into itself" check compares text. Fix: compare dev/ino of the target root.
13. MEDIUM: `cp -r a/b/ t` and `mv a/b/ t` go to `t/a/b/` (same `path_base` cause).
14. MEDIUM: an EXIT trap is lost when the last command of a subshell is exec'ed: `(trap 'echo bye' 0; /bin/true)`.
15. LOW: `"${@}"` without arguments gives one empty field; no tilde after `:` in assignments; `heredoc_fd` ignores write errors
    (full disk => truncated here-document); more than 16 redirections on a builtin are not undone; failed `dup2` is ignored;
    text after a NUL in a script or a substitution is dropped.

## Found sound so far, by reading only
Commit/checkpoint/flush order and block reuse rules of n2fs; superblock validation; bounds in IP, ICMP, UDP, DHCP and DNS parsing
(name compression only goes backwards); RST/SYN checks; ICMP errors only affect SYN_SENT with the right sequence number.

## Remaining
- Baselines: `make check` in `fs`, `net`, `user`; `make -C net check-tap`.
- fs: independent checker from FS.md, run after cuts and against fsck on fuzzed images; cut inside a sector; setattr in the
  fuzzer; ENOSPC, maximum sizes, link/chmod/utimens/statfs; fsck repair (implement if small, else specify).
- net: tests for 7-9; property tests at several loss rates; mutator from real traces.
- user: differential cases against dash, coreutils and GNU make; read `make.c`; ASan with long arguments and odd names.
- Fixes, one commit each with its test; `git merge main`; final version of this file.
