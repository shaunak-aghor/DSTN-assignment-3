# mini ext4fuse

A small version of the ext4 FUSE file system: same on-disk format, simpler code.

```
mini/
├── Makefile
├── include/
│   ├── ext4.h          on-disk constants, field helpers, shared state
│   ├── disk.h
│   ├── journal.h
│   ├── dir.h
│   └── ops.h
└── src/
    ├── disk.c          CRC32C, superblock (restore from the group 1 backup), descriptors,
    │                   inodes, bitmaps, block and inode allocation, extents
    ├── journal.c       transactions, JBD2 commit, checkpoint, recovery at mount
    ├── dir.c           directory entries and path lookup
    ├── ops.c           getattr, read, write, truncate, create, mkdir, unlink, rmdir,
    │                   rename, link, symlink, readlink, chmod, chown, utimens
    ├── main.c          FUSE callbacks, logging, main -> build/ext4fuse
    └── ext4backup.c    backup of the used blocks -> build/ext4backup
```

## What is implemented

### Mount and unmount (`disk.c`, `journal.c`)

The mount runs these steps in order before FUSE starts:

1. **`fs_load`** opens the image and reads the 1024-byte superblock at byte 1024. `sb_ok` checks
   the magic number `0xEF53` and the superblock's CRC32C. It then reads the geometry (blocks per
   group, inodes per group, number of groups), the checksum seed (CRC32C of the file system
   UUID), and the group descriptor table at block 1.
2. **`restore_sb`** runs if the superblock is damaged. It looks for the backup superblock in
   group 1 (trying 8192, 16384 and 32768 blocks per group), checks its magic number, checksum
   and group number, sets its group number to 0 and writes it as the new primary copy. The
   backup's free counts are old, so they are summed again from the group descriptors.
3. **`jnl_open`** reads the journal inode (inode 8) and the journal superblock (journal block 0),
   checks the JBD2 magic `0xC03B3998`, and calls `recover`. It then switches the journal to the
   CSUM_V3 checksum format, which `e2fsck` expects on an image with `metadata_csum`.
4. **`fs_open`** sets the "needs recovery" flag in the superblock while the image is mounted.
5. **`fs_close`** (called when FUSE unmounts) clears that flag again and closes the image.

### Checksums (`disk.c`, `dir.c`)

Every metadata structure the code writes gets its CRC32C checksum, so `e2fsck` accepts the image:

| Structure | Function | What is checksummed |
|---|---|---|
| superblock | `sb_csum` | the first 1020 bytes |
| group descriptor | `gd_csum` | seed + group number + the 32-byte descriptor (low 16 bits kept) |
| block and inode bitmaps | `store_bitmap` | seed + the bitmap bytes of one group (low 16 bits in the descriptor) |
| inode | `iwrite` | inode seed (seed + inode number + generation) + the 256-byte inode |
| directory block | `dir_write` | inode seed of the directory + the block, stored in a 12-byte tail entry |
| journal superblock, descriptor, commit block, logged copies | `jsb_write`, `commit` | JBD2 CSUM_V3 rules |

`crc32c` computes CRC32C bit by bit (no lookup table), without the final inversion, as ext4 uses it.

### Block layer (`disk.c`, `journal.c`)

- **`bread` / `bwrite`** read and write one 4 KiB block of the image with `pread` / `pwrite`.
  File data uses these directly.
- **`mread` / `mwrite`** are for metadata. `mwrite` does not write to the disk: it keeps a copy
  of the block in the running transaction. `mread` returns the transaction's copy if there is
  one, otherwise the block on disk. So an operation always sees its own changes, and nothing
  reaches the disk before the commit.

### Inodes (`disk.c`)

- **`iread` / `iwrite`** find the inode in its group's inode table (`ipos`: group =
  (ino - 1) / inodes per group, then block and offset in the table) and read or write the
  256 bytes. `iwrite` sets the inode checksum first.
- **`isize` / `set_isize`** read and write the 64-bit file size (low and high halves).

### Allocation (`disk.c`)

- **`load_bitmap`** returns a group's block or inode bitmap. A group that mkfs left
  uninitialised (`BLOCK_UNINIT` / `INODE_UNINIT` flag) has no bitmap on disk yet, so it is built
  in memory: the superblock backup, descriptor block, both bitmaps and the inode table are marked
  used, and the padding bits after the last block or inode are set to 1.
- **`store_bitmap`** writes a bitmap, sets its checksum in the descriptor and clears the UNINIT
  flag.
- **`balloc(goal)`** allocates one block. It starts at the goal (usually the block after the
  file's previous block, so files stay contiguous), searches that group and then the next ones,
  skipping full groups. It updates the bitmap, the group's free count and the superblock's free
  count.
- **`bfree(blk, len)`** frees a run of blocks in one group and adds them back to both counts.
- **`ialloc(is_dir)`** takes the first free inode, updates the free counts, the directory count
  of the group, and the group's "unused inodes" mark (inodes past it are never checked by
  `e2fsck`, so it must move when a new inode is used).
- **`ifree`** does the reverse.

### Extents (`disk.c`)

A file's blocks are described by extents stored directly in the inode (`i_block`, depth 0):
up to 4 extents, each mapping a run of up to 32768 logical blocks to contiguous physical
blocks.

- **`bmap(inode, lblk)`** returns the physical block for a logical block, or 0 for a hole.
- **`ext_add(inode, lblk, pblk)`** maps one more block. If it continues the last extent
  (both logically and physically) the extent just grows by one; otherwise a new extent is
  inserted in sorted order. It also updates the inode's block count.
- **`ext_truncate(inode, n)`** frees every block at or after logical block `n`: whole extents
  are freed and removed, and an extent that crosses `n` is shortened.

### Directories and paths (`dir.c`)

Directories are linear: a list of entries (inode, record length, name length, type, name) in
4 KiB blocks, each block ending with a checksum tail.

- **`dir_iter`** calls a function for every entry of a directory (used by `readdir`, lookup and
  the "is it empty" check).
- **`dir_lookup`** finds a name and returns its inode number.
- **`dir_add`** looks for an entry with enough unused space after its name, splits it, and puts
  the new entry there. If no block has room, it allocates a new block for the directory.
- **`dir_remove`** removes an entry by giving its space to the previous entry in the block (or,
  if it is the first entry, by setting its inode to 0).
- **`dir_init`** creates the first block of a new directory with `.` and `..`.
- **`dir_set_parent`** changes `..` when a directory moves to another parent.
- **`resolve`** walks a path from the root directory, one name at a time.
- **`resolve_parent`** splits a path into its parent directory's inode and the last name.

### File operations (`ops.c`, called from the FUSE callbacks in `main.c`)

| Operation | What it does |
|---|---|
| `op_getattr` | fills `stat` from the inode: type and permissions, link count, owner, size, blocks, and the three times with nanoseconds |
| `readdir` | lists every entry through `dir_iter` |
| `op_read` | copies data block by block; holes and bytes past the end of the file read as zeros |
| `op_write` | writes block by block; a hole gets a new block next to the previous one (`balloc` + `ext_add`); a partial block is read, changed and written back; grows the size and sets mtime and ctime |
| `op_truncate` | frees the blocks past the new size, zeroes the rest of the last block, sets the size (also used for `open` with `O_TRUNC`) |
| `op_create` | allocates an inode (regular file, owner from the caller, empty extent header) and adds its name |
| `op_mkdir` | same for a directory, plus its first block with `.` and `..`, and one more link for the parent |
| `op_unlink` | removes the name and lowers the link count; at 0 the inode and its blocks are freed |
| `op_rmdir` | checks that the directory is empty, removes the name, frees it, and lowers the parent's link count |
| `op_rename` | removes the target if it exists, adds the new name, removes the old one; a directory moved to another parent gets a new `..` and both parents' link counts change |
| `op_link` | adds a second name for a file and raises its link count |
| `op_symlink` | creates a "fast" symlink: the target is stored inside the inode itself |
| `op_readlink` | returns the target (fast links from the inode, slow links made by other tools from their block) |
| `op_chmod` | changes the permission bits, keeps the file type |
| `op_chown` | changes the owner and/or group (32-bit ids, both halves) |
| `op_utimens` | sets atime and mtime, including "now" and "leave unchanged" |
| `statfs` | block and inode totals and free counts from the superblock (used by `df`) |

New inodes, directories and files get the caller's uid and gid. `-o default_permissions` makes
the kernel check permissions, and `-s` runs the daemon single-threaded.

### Journal (`journal.c`)

Each FUSE callback that changes the image ends with **`fs_done`**: if the operation succeeded,
its transaction is committed; if it failed, the transaction's blocks are dropped and the
superblock and descriptors are read back from the disk, so nothing of it remains.

**`commit`** works in four steps:

1. The changed group descriptors and the superblock are added to the transaction with fresh
   checksums. File data, already written, is flushed (`fsync`). The journal superblock gets
   `s_start` (where the log starts) and the transaction number.
2. A descriptor block (one tag per metadata block: home block number, flags, checksum) and the
   copies of the blocks are written into the log, then flushed.
3. The commit block is written and flushed. From here on the operation is durable.
4. Checkpoint: every block is written to its real place, flushed, and the journal superblock
   says "log empty" again (`s_start = 0`).

**`recover`** runs at mount. If `s_start` is not 0, a crash happened during a commit. If the
descriptor and the commit block with the expected sequence number are both there, the logged
copies are written to their real places. If the commit block is missing, the transaction never
happened and is ignored. Either way the log is then marked empty.

### Logging (`main.c`, `disk.c`, `journal.c`)

Everything is printed to stderr in plain words: the superblock and journal checks at mount, each
operation with its result (`create file /a: ok`, `remove directory /d: Directory not empty`),
read and write sizes, every commit, replays, superblock restores, and the unmount.

### Backup tool (`ext4backup.c`)

- **`save`** loads the superblock and descriptors (read-only), refuses an image whose journal is
  not empty, then goes through every group's block bitmap and writes each used block as
  (block number, 4096 bytes) after a small header. Free blocks are skipped, so the backup is
  about as big as the used space.
- **`restore`** creates an image of the original size (all zeros) and writes every saved block
  back to its place.

## 1. Install the tools (once)

```console
sudo apt install build-essential libfuse3-dev fuse3 e2fsprogs
```

## 2. Build: what `make` does

`make` runs three commands. You can type them yourself:

```console
mkdir -p build
gcc -Wall -O2 -D_FILE_OFFSET_BITS=64 -Iinclude -I/usr/include/fuse3 -o build/ext4fuse \
    src/main.c src/ops.c src/dir.c src/journal.c src/disk.c -lfuse3
gcc -Wall -O2 -Iinclude -o build/ext4backup src/ext4backup.c src/journal.c src/disk.c
```

- The first builds the FUSE daemon `build/ext4fuse`. `-Iinclude` finds our headers,
  `-I/usr/include/fuse3` finds `fuse.h`, `-lfuse3` links libfuse, and `-D_FILE_OFFSET_BITS=64`
  allows offsets past 2 GiB.
- The second builds the backup tool `build/ext4backup`. It does not need FUSE.

## 3. Make an image: what `make image` does

`make image` runs `../scripts/mkimg.sh test.img 128M 8192`. By hand that is:

```console
truncate -s 128M test.img
mkfs.ext4 -q -F -b 4096 -I 256 -g 8192 -L dstn \
  -O ^dir_index,^flex_bg,^64bit,^resize_inode,^ext_attr,^orphan_file,^inline_data,^fast_commit,^metadata_csum_seed \
  -E lazy_itable_init=0,lazy_journal_init=0,root_owner=$(id -u):$(id -g) \
  test.img
e2fsck -fn test.img
```

- `truncate` makes an empty 128 MiB file.
- `mkfs.ext4` writes an ext4 file system into it: 4 KiB blocks (`-b`), 256-byte inodes (`-I`),
  8192 blocks per group (`-g`, so 4 groups, with superblock backups in groups 1 and 3).
  `-O ^feature` turns off the features this code does not implement. `root_owner` makes you
  the owner of `/`, so you can create files without sudo.
- `e2fsck -fn` checks the new image (`-f` force, `-n` change nothing).

To look inside: `dumpe2fs -h test.img` (superblock), `debugfs -R "ls -l /" test.img` (files).

## 4. Clean: what `make clean` does

```console
rm -rf build test.img
```

## 5. Mount

```console
mkdir -p mnt
./build/ext4fuse test.img mnt -f
```

- `test.img` is the image, `mnt` the empty directory where the files appear.
- `-f` keeps the daemon in the foreground, so its log is printed in this terminal. Stop it with
  `fusermount3 -u mnt` from another terminal (or Ctrl-C here).
- Without `-f` the daemon runs in the background and the log is lost.
- `-d` also prints every request the kernel sends (very verbose).

The daemon checks the superblock and the journal before mounting. The log starts like this:

```
superblock: magic 0xEF53 found, checksum ok, 32768 blocks, 4 groups, 26605 free blocks, 32757 free inodes
journal: magic 0xC03B3998 found, 4096 blocks
journal: log is empty, nothing to replay
mount: ready
```

## 6. Use it and watch the log

In a second terminal:

```console
mkdir mnt/docs
echo hi > mnt/docs/a.txt
cat mnt/docs/a.txt
ln -s docs/a.txt mnt/link
mv mnt/docs/a.txt mnt/docs/b.txt
chmod 600 mnt/docs/b.txt
rm mnt/docs/b.txt
rmdir mnt/docs
df -h mnt
```

The first terminal shows each operation, its result, and the journal transaction that saved it:

```
journal: transaction 1 committed and checkpointed (7 blocks)
create directory /docs: ok
journal: transaction 2 committed and checkpointed (5 blocks)
create file /docs/a.txt: ok
journal: transaction 3 committed and checkpointed (4 blocks)
write 3 bytes to /docs/a.txt at offset 0
open file /docs/a.txt: ok
read 3 bytes from /docs/a.txt at offset 0
symlink /link -> docs/a.txt
...
remove directory /docs: ok
```

A failed operation prints the reason, for example `remove directory /docs: Directory not empty`,
and `journal: operation failed, N changed blocks dropped`: nothing of it reaches the disk.

## 7. Unmount and check

```console
fusermount3 -u mnt
e2fsck -fn test.img
```

The daemon prints `unmount: image closed cleanly`, and `e2fsck` must report no errors.

## 8. Crash and recovery

Every operation is written to the journal first, then to its real place, then the journal is
marked empty. To see a crash, kill the daemon while it works:

```console
./build/ext4fuse test.img mnt -f &
cp -r /usr/include/linux mnt/ &
sleep 1; kill -9 %1               # the daemon dies without unmounting
fusermount3 -u mnt                # remove the dead mount
debugfs -R logdump test.img       # "Journal starts at block 0" = log empty, else a transaction is waiting
./build/ext4fuse test.img mnt -f        # the next mount replays the log if needed
```

If the kill came between the commit and the checkpoint, the mount prints
`journal: log is not empty ... recovering` and `journal: replayed transaction N (M blocks)`.
Either way `e2fsck -fn test.img` is clean after the next unmount.

## 9. Superblock restore

```console
dd if=/dev/zero of=test.img bs=1024 seek=1 count=1 conv=notrunc    # destroy the superblock
e2fsck -fn test.img                                                # now reports a bad superblock
./build/ext4fuse test.img mnt -f
```

The log shows `superblock: bad magic number or checksum, looking for a backup` and
`superblock restored from the backup in group 1`, and the files are all there.

## 10. Backup

Unmount first, then:

```console
./build/ext4backup save test.img test.bkp       # prints "saved N of 32768 blocks"
ls -l test.img test.bkp                   # the backup holds only the used blocks
./build/ext4backup restore test.bkp copy.img
e2fsck -fn copy.img
debugfs -R "ls -l /" copy.img
```

`save` refuses an image whose journal is not empty: mount and unmount it once first.

## Problems

| Message | Fix |
|---|---|
| `fuse.h: No such file or directory` | `sudo apt install libfuse3-dev` |
| `cannot mount test.img` | read the log lines above it; `e2fsck -fn test.img` |
| `Transport endpoint is not connected` | the daemon died: `fusermount3 -u mnt` |
| `Device or resource busy` | a shell is inside `mnt`: `cd` out, then unmount |

## What is not implemented, and why

| Not implemented | Why |
|---|---|
| **Extent trees** (more than 4 extents per file) | Index blocks, splitting and merging tree nodes would roughly double the extent code. With `balloc` keeping files contiguous, 4 extents cover normal files; a badly fragmented file fails with `EFBIG`. |
| **Slow symlinks** (creating targets of 60+ characters) | They need a data block and extent like a file. Fast links cover normal paths; long targets give `ENAMETOOLONG`. Reading slow links made by other tools does work. |
| **Hashed directories** (`dir_index`) | The hash tree is a large separate structure. The image is made with `^dir_index`, and linear search is fine for small directories. |
| **Several transactions in the log** | Every operation is checkpointed right after its commit, so the log holds at most one transaction. This removes the need for a checkpoint list, wrap-around, and the "freed block reused before checkpoint" problem (quarantine). It costs more writes per operation. |
| **Revoke records** | They are only needed when the log holds several transactions and a freed block is reused; with one transaction at a time that cannot happen. |
| **Replaying logs written by Linux or `debugfs`** | Recovery reads only the format this program writes (one descriptor, CSUM_V3 tags, no escaping, no revokes). An image with a foreign log should be fixed with `e2fsck` first. |
| **Escaped blocks in the log** | A metadata block starting with the JBD2 magic number would need escaping; ext4 metadata practically never does, so it is skipped. |
| **Orphan list** (deleting a file that is still open) | The high-level FUSE API already handles this: it renames an open file to `.fuse_hidden...` and deletes it at the last close. A crash in between leaves that hidden file, which `e2fsck` or a later `rm` cleans up. |
| **Atomic rename flags** (`RENAME_NOREPLACE`, `RENAME_EXCHANGE`) | Rarely used; they return `EINVAL`. |
| **Moving a directory into its own subdirectory check** | Not checked; the common `mv` cases work. The kernel rejects most of these cases itself. |
| **Timestamps after 2038** | The two extra epoch bits are not set; times are stored as 32-bit seconds plus nanoseconds. |
| **Updating the backup superblocks** | Linux does not update them either during normal use; only the primary copy is written. |
| **Rebuilding a damaged group descriptor table** | Restore copies the superblock only; the primary descriptor table is assumed to be intact. |
| **Extended attributes, ACLs, inline data, `flex_bg`, 64-bit, other block or inode sizes** | Turned off when the image is made (`make image`); supporting them is not needed for the assignment. |
| **Multithreading** | The daemon runs with `-s` (one request at a time), so there are no locks. |
| **Detailed error handling** | Most I/O errors on a healthy image file cannot happen, so many return values are not checked. A failed operation still drops its whole transaction. |
