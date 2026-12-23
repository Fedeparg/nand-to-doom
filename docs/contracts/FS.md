# Contract: n2fs, the file system (v1)

Normative for `fs/` (library, `mkfs.n2fs`, `fsck.n2fs`, `n2fs-tool`) and for the kernel's VFS adapter.
API: `fs/n2fs.h`. What the embedder provides: `fs/n2fs_port.h`.
All integers are little-endian and serialised byte by byte. "Block" = 4096 bytes = 8 sectors; block 0 starts at
the first sector of the file-system region (`fs_sector` in the disk header, SOFTWARE.md §6); every address below is relative to the region.

## 1. Layout

| Blocks | Content |
|---|---|
| 0 | superblock (first sector; rest zero) |
| 1 … | journal: 1 header block + log area |
| then | block bitmap · inode bitmap · inode table · orphan block (1) |
| `data_start` … `total-2` | data area (file data, directory blocks, indirect blocks, long symlinks) |
| `total-1` | backup superblock (identical copy) |

The areas are contiguous and in this order, so the whole layout follows from `total_blocks`, `journal_blocks`
and `itab_blocks`; mount recomputes it and refuses a superblock that disagrees.
Limits: 128 ≤ total ≤ 2^24 blocks (64 GiB). Trailing sectors that do not fill a block are unused.

### Superblock (one sector; written only by mkfs)
| Off | Field |
|---|---|
| 0 | magic `N2FSv1\0\0` |
| 8 | u32 block size = 4096 |
| 12 | u32 total_blocks |
| 16 / 20 | u32 journal_start (=1) / journal_blocks (including its header) |
| 24 / 28 | u32 block bitmap start / blocks |
| 32 / 36 | u32 inode bitmap start / blocks |
| 40 / 44 | u32 inode table start / blocks |
| 48 | u32 inode_count = 32 × inode table blocks |
| 52 | u32 orphan block |
| 56 | u32 data_start |
| 60 | u64 fs_id |
| 68 | i64 creation time (Unix seconds) |
| 508 | u32 CRC-32 of bytes 0..507 |

CRC-32 everywhere is the reflected 0xEDB88320 polynomial, init and final xor 0xFFFFFFFF.
The superblock holds no mutable state: free counts are recomputed from the bitmaps at mount. If block 0 is damaged, mount uses the backup.

### Bitmaps
Bit *n* is byte *n*/8, bit *n*%8 (LSB first) of the area; 1 = in use. Block bitmap: one bit per block of the region
(all non-data blocks are set). Inode bitmap: one bit per inode number; bit 0 is set (inode 0 does not exist). Bits past the end are set.

### Inodes (128 bytes, 32 per block; inode *n* is at index *n*; the root directory is inode 1)
| Off | Field |
|---|---|
| 0 | u32 mode (`N2D_S_IF*` + 07777) |
| 4 | u32 nlink (directories: 2 + number of subdirectories) |
| 8 / 12 | u32 uid / gid |
| 16 | u64 size |
| 24 / 32 / 40 | i64 atime / mtime / ctime, seconds |
| 48 | u32 blocks allocated (data + indirect) |
| 52 | u32 generation (incremented each time the inode number is reused) |
| 56 | u32 parent inode (directories; root: itself) or rdev (device nodes) |
| 60 | u32 reserved, 0 |
| 64 | u32 map[16]: 14 direct, 1 single-indirect, 1 double-indirect |

Indirect blocks are arrays of 1024 u32 block numbers. 0 means a hole (reads as zero). An indirect block with no pointers left is freed.
Maximum file size 4 GiB − 4096 (fits `st_size`). Nothing is mapped at or beyond the end of file.
**Bytes of the last block beyond the end of file are undefined on disk**; whoever extends a file zeroes them.
Symlinks: target of 1..4095 bytes; up to 64 bytes it is stored in the `map` area (blocks = 0), otherwise in one block at map[0].
Freed inodes are zeroed except for the generation. Inode 0 is never used, so all its 128 bytes stay zero, the generation too.

### Directories
Size is a multiple of 4096, never sparse; an empty directory has size 0. `.` and `..` are **not stored**: readdir and lookup
synthesise them from the inode number and `parent`. Each block is an independent slotted page:

| Off | Field |
|---|---|
| 0 | u32 magic 0x4244324E (`N2DB`) |
| 4 | u16 nslots |
| 6 | u16 live entries |
| 8 | u16 heap_start: names live in [heap_start, 4096) |
| 10 | u16 sum of the lengths of live names |
| 12 | u32 reserved, 0 |
| 16 + 12·i | slot i: u32 inode (0 = free slot), u32 hash (FNV-1a of the name), u16 name offset, u8 name length (1..255), u8 type (mode >> 12) |

Names are not NUL-terminated; any byte except `/` and NUL. Slot indices never change while an entry lives (compaction moves only names),
so the **readdir cookie** (block·512 + slot + 2; 0 = `.`, 1 = `..`) is stable: entries that exist during the whole scan are returned exactly once.
Insertion: first block in order for which `16 + 12·nslots' + live name bytes + new length ≤ 4096`, lowest free slot, otherwise a new slot;
if no block fits, a block is appended. When a block's last entry goes, its slots reset; empty blocks at the end of the directory are freed.

### Orphan block
u32 magic 0x524F324E (`N2OR`) + 1023 u32 inode numbers (0 = empty). Lists inodes with no names left (nlink 0) that were
still held open. Mount frees them.

## 2. Journal

Metadata is journaled physically (whole blocks); **file data is ordered**: written in place, and flushed before the
transaction that makes it reachable. "Metadata" is bitmaps, inodes, directories, indirect blocks, long symlinks, the orphan block, and
these two kinds of data block: the last block of a file being shortened (its tail is zeroed atomically with the truncate), and any
data block whose copy is still in the log.

Header (first sector of the first journal block): `N2JH` magic u32 0x484A324E, u32 0, u64 start_seq, u64 fs_id, …, CRC-32 at 508.

The log area is linear, not circular. A transaction with n blocks takes D = ceil(n/508) descriptor blocks followed by the n block images:

| Off | Descriptor field |
|---|---|
| 0 | u32 magic 0x444A324E (`N2JD`) |
| 4 | u32 n, blocks in the whole transaction |
| 8 | u64 seq |
| 16 | u64 fs_id |
| 24 | u32 index of this descriptor (0..D-1) |
| 28 | u32 CRC-32 of this descriptor block with this field zero |
| 32 + 8·i | u32 home block, u32 CRC-32 of the image |

There is no separate commit block: a transaction is committed exactly when all its descriptors and all its images match their
checksums, so a torn or partial write is recognised in whatever order the sectors reached the disk.

**Commit**: (1) write dirty data in place; (2) if anything was written since the last flush, flush; (3) append the transaction; (4) flush. After (4) it is durable.

**Checkpoint** (log full, clean unmount, or a block shortage): write the newest committed image of every logged block home; flush; write the header with
`start_seq` = next sequence number; (flushed before the next log write). The log is then empty.

**Replay** at mount: starting at the beginning of the log area with seq = start_seq, accept transactions while they are valid and consecutive;
write the newest image of each block home; flush; write the header with `start_seq` = (first seq not accepted) + 1; flush.
The +1 guarantees that the sequence number of a half-written transaction is never used again. Replay is idempotent: a power cut during replay just repeats it.
A read-only mount writes nothing: it reads logged blocks from the log.

**Damaged header** (it is the only sector that is overwritten in place without a second copy): mount takes `start_seq` from the descriptor
at the beginning of the log if that is intact, and otherwise takes the log for empty, with a number above every one found in it. The
transactions there are either newer than the last checkpoint or all at home already, and in the second case replaying them can only undo
data overwritten in place since then and not synced. This relies on the header being on disk before the log is overwritten (step order
of the checkpoint), so no power cut can leave both a damaged header and a log that is a mixture of old and new. Two independent faults
can: a header that rots, and a cut that tears the first commit after a checkpoint before the next mount. That case is not covered.
Every writable mount writes a new header; fsck reports the damage.

An intact descriptor (checksum, `fs_id`, expected seq) whose contents are impossible (home block outside the metadata and data areas,
more blocks than the log has left) does not come from a power cut: mount returns `-EIO`.

**Block reuse rules** (they replace revoke records):
1. A block freed by a transaction is not reused until that transaction is durable.
2. A block with an image in the log is not reused until the next checkpoint.
(A write to a block that has an image in the log is itself journaled, never done in place, so replay cannot bring back old contents.)

When only such blocks are left, the library commits and checkpoints to release them, so they never cause a false ENOSPC.

## 3. Guarantees

After a power cut at any moment (writes since the last completed flush lost, reordered or torn, also inside a sector) and a mount:
- The metadata is exactly the state after some prefix of the operations executed, and that prefix includes everything before the last successful `sync`/`fsync`.
  Every operation (create, unlink, rename, truncate of any size, …) is atomic. A `write` is a sequence of atomic pieces:
  up to 16 blocks each (the first one ends at a block boundary), or a single block if the whole piece does not fit in the free space.
- File data is at least as new as the recovered metadata.
- Data of files not touched since the last `sync`/`fsync` is intact. Data overwritten in place since then may be old, new, or a mix of sectors.
- A file never shows a block of another file, nor stale disk content.
- `fsync(ino)` is equal to `sync()`: it commits everything.
- Nothing is committed on a timer: the embedder should call `n2fs_sync` every few seconds.

**I/O errors and detected corruption** return `-EIO`. If one hits half-way through a modification, the instance is *poisoned*: nothing more is written,
all further modifications and syncs return `-EIO`, and the disk keeps the last committed state.

## 4. Semantics the VFS must know

- Unlink while open: the VFS calls `n2fs_hold(ino)` when it starts using an inode (open file, cwd, …) and `n2fs_release(ino)` when done.
  An inode without names is freed at once if not held, otherwise it goes to the orphan block and is freed by the last release, or by the next mount.
  At most 1023 such inodes; beyond that unlink returns `-ENFILE`.
- The library does not check permissions and does not update atime on reads (`setattr` can set it).
- Error precedence. Common: name longer than 255 → ENAMETOOLONG; empty name or one with `/` or NUL → EINVAL; parent not a directory → ENOTDIR.
  - `unlink`: `.`/`..` → EISDIR; ENOENT; directory → EISDIR.
  - `rmdir`: `.` → EINVAL; `..` → ENOTEMPTY; ENOENT; ENOTDIR; root → EBUSY; ENOTEMPTY.
  - `create/mkdir/symlink/link`: `.`/`..` or existing → EEXIST; parent already removed → ENOENT; then EMLINK, ENOSPC. `link` to a directory → EPERM (first).
  - `rename`: `.`/`..` → EINVAL; source missing → ENOENT; new parent already removed → ENOENT; new parent is the source or below it → EINVAL; same inode → success, nothing changes;
    source directory over non-directory → ENOTDIR; non-directory over directory → EISDIR; target not empty → ENOTEMPTY; EMLINK; ENOSPC.
- ENOSPC is exact: an operation fails with it only if it needs more blocks (data + indirect + directory) or inodes than are free, and then changes nothing. `write` returns a short count if at least one byte fitted.
- Link limit 65535.

## 5. Embedding

- Callbacks: `struct n2fs_port` in `fs/n2fs_port.h` (`read write flush alloc free now`, optional `lock unlock`), all relative to the region.
  `flush` must be the device's durability point (MACHINE.md BLK command 3). The core also needs `memcpy memset memcmp`.
- Compile `fs/{cache,inode,dir,ops,super,check}.c` (`check.c` only for fsck). Memory: 4 KiB per cache block (default 256) plus about 12 bytes per
  journal block and 1 bit per disk block, all allocated at mount. Stack: below 1.5 KiB.
- `struct n2d_stat` from `struct n2fs_attr`: `st_size = size`, `st_blocks = blocks * 8`, `st_blksize = 4096`. `off_t` is 32-bit signed: the VFS should refuse offsets above 2^31−1.
- `getdents64`: call `n2fs_readdir` until the user buffer is full; keep the cookie of the last entry that fitted as the file offset.
- `fsck.n2fs -y` (`n2fs_repair`) restores a damaged superblock copy from the other one and the journal header, nothing else.
- Tools: `mkfs.n2fs`, `fsck.n2fs`, `n2fs-tool` find the region through the `N2DDISK1` header by themselves; `-o`/`-s` override it. `mkfs.n2fs` output is deterministic.
