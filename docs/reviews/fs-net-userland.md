# Review of `fs/`, `net/`, `user/`

Independent review: every fix below is a commit of its own, with a test that was seen failing first. Severity is for the use the project
makes of the part; "hostile image" and "hostile peer" need an attacker.

## Fixed

### n2fs and its glue
| Sev. | Finding | Test |
|---|---|---|
| HIGH, hostile image | a directory entry that points to an ancestor: a rename below it never returned | kernel n2d-fs-hostile |
| MEDIUM | the journal header, overwritten in place at every checkpoint, had no copy: a cut inside that sector, or one bad bit, and the file system could not be mounted. Mount now finds the start of the log in the log | test_crash (torn sectors, lost header) |
| MEDIUM, hostile image | names with `/` or NUL were given to programs: `rm -r` would have followed `../x` | unit damaged |
| LOW, hostile image | an intact transaction that names an impossible block was taken for the end of the log: it and all after it vanished, and fsck said clean. Now `-EIO` and a report | test_fuzz with icheck |
| LOW, hostile image | looking at an entry whose inode has no links poisoned the mounted instance | unit damaged |
| LOW, hostile image | an inode in use that the bitmap calls free was given away and overwritten | unit damaged |
| LOW, damaged image | fsck said nothing about a generation number in inode 0, which nobody ever writes (icheck did; FS.md now says so) | unit damaged; `san_fuzz -s 1000 -n 11197` |
| LOW | `st_blocks` was the size, not what the file occupies | kernel ktest `mnt` |

New judges: `fs/tests/icheck.c`, a checker written from FS.md without looking at fsck's code. It must accept every image of the crash test,
and fsck may not call clean what it rejects. The crash test tears sectors inside and loses the journal header at random moments; the fuzzer
also changes attributes.

`test_unit` (`test_checkpoint`) makes commits that find the log full, and requires that the checkpoint in them writes home only what earlier
transactions committed: byte for byte against the replayed log when the header empties it, and with a power cut after every sector. The random
crash test found the mutant that breaks this rule only with luck. The library was right. `mutants.sh` now runs `test_unit` too.

`fsck.n2fs -y` restores a damaged superblock copy and the journal header, which follow with certainty from what is left. It does nothing else.

### n2net
| Sev. | Finding | Test |
|---|---|---|
| MEDIUM, hostile peer | two desynchronised ends answered each other for ever (ACK war): at most 4 such answers a second | ack_war |
| LOW/MEDIUM, hostile peer | the ACK of a segment with any old sequence number was believed: a blind attacker had to guess only that | blind_ack |
| LOW/MEDIUM, hostile peer | a SYN flood closed a listener for two minutes at a time | syn_flood |
| LOW, hostile peer | connections in TIME_WAIT had no limit (now 256, oldest first) | time_wait_limit |
| LOW | a truncated DNS answer was "no such name" | dns |

### sh, make, utilities
| Sev. | Finding | Test |
|---|---|---|
| HIGH, data loss | `rm -r ../`, `./`, `dir/../` removed the contents; `//` was not refused | tools/rm-dots; target rm-root |
| HIGH | `cp -r . sub` copied its own output until the path was too long | tools/cp-into-itself |
| HIGH | make: a target without prerequisites or recipe (`FORCE:`, `header.h:`) was "No rule to make target" | make/make-force, make-force-nested, make-dep-file, make-no-recipe-targets |
| MEDIUM | make: `-e` had no effect; `.DELETE_ON_ERROR` was ignored; of several `::` rules for a target only the last recipe ran, silently (now an error) | make/make-e, make-e-recursive, make-delete-on-error, make-double-colon |
| MEDIUM | sh: `a=1 b=$a` left `b` empty | shell cases |
| MEDIUM | sh: quotes, braces and substitutions nested in `${x-word}` ended in the wrong place; `"${@}"` without arguments was one empty field | shell cases |
| MEDIUM | sh: the EXIT trap of a subshell was lost when its last command was a program | shell cases |
| MEDIUM | sh: a here-document cut short by a full disk was used as if whole | unit full disk |
| LOW | sh: no `~` after `:` in assignments | shell cases |
| MEDIUM | `cp -r d f` onto a file reported success; `cp -r a/b/ t`, `mv a/b/ t`, `cp -r .. t` went to the wrong place | tools/cp-dir-onto-file, trailing-slashes |
| MEDIUM | `uniq` cut lines at a NUL and merged lines that differ after one | tools/uniq-nul |
| LOW | `grep`, `sed`: an interval above 255 or reversed was searched as plain text | edge/regex-intervals |
| LOW | `find a/ -name a` missed `a/` | tools/find-start-slash |

`tests/user/cases/edge.t` keeps the comparisons with coreutils that found nothing (odd names, 10 000-character arguments, 70 000-character lines, NULs).

## What a full fsck repair would need
Not implemented: none of it is small, and each step can destroy data if the one before was wrong. In this order, on an image that mounts
read-only, all through the journal and in transactions that leave the image no worse than before:
1. Inode table: clear inodes with an impossible type; cut the size and the block pointers at the first pointer out of range.
2. Blocks claimed twice: the first inode in number order keeps the block, the other gets a copy.
3. Directories: drop entries with bad names, with an inode out of range or free, second entries for a directory, and entries that close
   a cycle; rebuild blocks whose slot table is inconsistent. Set `parent` from the entry found.
4. Unreachable inodes with links go to `/lost+found` as `#<ino>` (the directory must exist beforehand: mkfs would have to create it).
5. Link counts from the entries counted; bitmaps and free counts from what steps 1 to 4 reached.
6. Run the check again; anything but clean is an error.

Until then the way out is a read-only mount and a copy (`n2fs-tool IMAGE extract`).

## Open
- One unexplained failure of `test_crash`, a deterministic program, in `make -C fs check` at `aad33ad` (load about 20): "full" profile, seed 1,
  cut 1636 of 1753, variant 0, "inode bitmap: bits beyond the last inode are clear". The same binary then ran the same sequence 12 times, and
  builds that fill uninitialised stack variables with zeros or a pattern 24 times (heap garbage varied with `MALLOC_PERTURB_`): all pass, with
  the same output to the byte. So no uninitialised value was found; a bit changed in the memory of this virtual machine would look like
  this, but that is not proven. If it comes back, keep the binary and the log.
  Later, at `69565ec`: the "full" profile with seed 1 (`test_crash -p full -s 1 -r 1`, now 1754 cut points) ran 520 more times in 23
  minutes with two other heavy jobs on the machine; every run passed with the same output to the byte. Still unexplained.
- The kernel fuzz timeout (`fuzz 1 10`, seen once at seed 9): not reproduced. Seed 9 alone passed 10 of 10 runs in 0.4 to 0.7 s, seeds 1 to 10
  passed 4 of 4 in about 4 s, at a load of 8 to 12. Load does not stretch 4 s to a 60 s limit, so take it for a rare real hang. One of the
  ten runs made 701 calls instead of 941: the same seed does not always do the same, which fits a dependence on timing.
- fsck is stricter than FS.md in places (uncleared free slots, `parent` of a regular file, bytes after a short symlink). FS.md should say so.
- n2net: the sequence-number choice and ports depend on the port's `random`; not judged here.
- There is no `expr`, and no umask anywhere (new files are 0666). `tests/user/host.py` does not notice a missing tool: it falls back to the
  host's, so only the run inside the system (`make -C user test`) tells.
- sh: no `umask`, `getopts`, `readonly`; more than 16 redirections on one builtin are not undone; a failed `dup2` is ignored; text after a
  NUL in a script is dropped.
- make: trailing blanks of a variable's value are trimmed (GNU make keeps them); chains deeper than 200 are an error; file times have
  whole seconds, so a change in the second of the build is missed.
- regex: a pattern with back-references gives up after 20 million steps and then says "no match".
- `diff` prints binary files as text. `sed` always ends its output with a newline.

## Read and found sound
Commit, checkpoint and flush order and block reuse of n2fs; superblock validation; ENOSPC (test_full, and the "full" profiles of the crash and
differential tests under icheck: no leak, and the journal keeps working); size limits up to 4 GiB in the library and 2 GiB in the kernel.
Bounds in IP, ICMP, UDP, DHCP and DNS parsing; RST and SYN checks; ICMP errors. The packet fuzzer already mutates frames recorded from live
connections, and `test random` varies loss up to 20 %, duplication, reordering and corruption, so neither needed a second one.
The bounds and the termination of the regular-expression engine.
