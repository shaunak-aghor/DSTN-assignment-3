# Repository Plan

## 1. Decisions

| Decision | Choice | Reason |
|---|---|---|
| Language | C11, `gcc` | Same language as the on-disk structures, direct byte access |
| FUSE interface | libfuse 3, high-level API (paths) | Simpler; our `namei` turns paths into inodes anyway (fuse-book, Ch. 4) |
| Threads | Single-threaded (`-s`) | No locking; one transaction at a time |
| Build | Plain `Makefile` | Small project, no generator needed |
| CRC32C | Own table-driven implementation | No extra dependency; checked against images from `mkfs.ext4` |
| Test oracle | `e2fsck -fn`, `debugfs`, `dumpe2fs` | An independent implementation of the same format |
| Supported format | `mkfs.ext4` with `^dir_index,^flex_bg,^64bit,^resize_inode,^ext_attr,^orphan_file,^inline_data,^fast_commit,^metadata_csum_seed` | Presentation, "Feature set" |
| Journal | Synchronous, one operation per transaction, ordered mode, quarantine instead of revoke records | Presentation, 2.3 |
| Extent depth | At most 1 (read: any depth) | Presentation, 1.3 |

## 2. Directory layout

```text
DSTN-assignment-3/
├── AGENTS.md                     coding rules
├── README.md                     build and run instructions
├── Makefile                      see section 3
├── .gitignore                    build/, mnt/, *.img
│
├── include/                      public headers (one per module, see section 2.1)
│   ├── common.h                  shared includes, struct fs forward declaration, MIN/MAX
│   ├── log.h                     LOG_DEBUG ... LOG_ERR
│   ├── byteorder.h               le16/le32/le64, be32, set_le32 ..., lo/hi combiners
│   ├── ext4_disk.h               ext4 on-disk structs and constants (little-endian)
│   ├── jbd2_disk.h               JBD2 on-disk structs and constants (big-endian)
│   ├── fs.h                      struct fs, fs_mount, fs_unmount
│   ├── blockdev.h                Block layer
│   ├── bcache.h                  Block layer
│   ├── journal.h                 Block layer (journal)
│   ├── recovery.h                mount-time recovery
│   ├── orphan.h                  Top layer: orphan list and open-inode table
│   ├── crc32c.h                  Metadata layer
│   ├── csum.h                    Metadata layer
│   ├── super.h                   Metadata layer
│   ├── inode.h                   Metadata layer
│   ├── bitmap.h                  Allocation layer
│   ├── alloc.h                   Allocation layer
│   ├── extent.h                  File layer
│   ├── file.h                    File layer
│   ├── dir.h                     Directory layer
│   ├── namei.h                   Path layer
│   ├── fsops.h                   POSIX operations used by the FUSE glue
│   └── backup.h                  bitmap-guided backup
│
├── src/                          core sources -> build/<mode>/libext4core.a
│   ├── util/log.c
│   ├── block/blockdev.c
│   ├── block/bcache.c
│   ├── jbd/journal.c
│   ├── jbd/checkpoint.c
│   ├── jbd/recovery.c
│   ├── meta/crc32c.c
│   ├── meta/csum.c
│   ├── meta/super.c
│   ├── meta/gdt.c
│   ├── meta/inode.c
│   ├── alloc/bitmap.c
│   ├── alloc/ialloc.c
│   ├── alloc/balloc.c
│   ├── file/extent.c
│   ├── file/file.c
│   ├── dir/dir.c
│   ├── path/namei.c
│   ├── path/link.c
│   ├── path/symlink.c
│   ├── path/rename.c
│   ├── fs/mount.c
│   ├── fs/fsops.c
│   ├── fs/orphan.c
│   ├── backup/backup.c
│   │
│   ├── fuse/                     -> build/<mode>/ext4fuse (only place with #include <fuse.h>)
│   │   ├── main.c
│   │   └── fuse_ops.c
│   └── tools/                    each file has its own main() -> build/<mode>/<name>
│       ├── ext4backup.c
│       └── ext4inspect.c
│
├── tests/
│   ├── unit/                     test_<module>.c -> build/<mode>/tests/test_<module>
│   │   ├── check.h               CHECK(), CHECK_EQ(), test runner macros
│   │   ├── test_alloc.c
│   │   ├── test_bitmap.c
│   │   ├── test_blockdev.c
│   │   ├── test_check.c
│   │   ├── test_crc32c.c
│   │   ├── test_csum.c
│   │   ├── test_dir.c
│   │   ├── test_dir_write.c
│   │   ├── test_endian.c
│   │   ├── test_ext4_disk.c
│   │   ├── test_extent.c
│   │   ├── test_extent_write.c
│   │   ├── test_file.c
│   │   ├── test_file_write.c
│   │   ├── test_fsops.c
│   │   ├── test_fsops_write.c
│   │   ├── test_gdt.c
│   │   ├── test_inode.c
│   │   ├── test_jbd2_disk.c
│   │   ├── test_journal.c
│   │   ├── test_links.c
│   │   ├── test_log.c
│   │   ├── test_namei.c
│   │   ├── test_orphan.c
│   │   ├── test_rename.c
│   │   └── test_super.c
│   ├── integration/              *.sh, run by make check
│   │   ├── lib.sh                fresh_image, mount_fs, unmount_fs, assert_fsck_clean
│   │   ├── t_attrs.sh
│   │   ├── t_create_write.sh
│   │   ├── t_inspect.sh
│   │   ├── t_journal.sh
│   │   ├── t_links.sh
│   │   ├── t_mkdir_rmdir.sh
│   │   ├── t_mount.sh
│   │   ├── t_orphan.sh
│   │   ├── t_readonly.sh
│   │   ├── t_recovery.sh
│   │   └── t_rename.sh
│   ├── crash/                    *.sh, run by make crash
│   │   └── t_crash_points.sh
│   └── images/                   generated by make images, not committed
│
├── scripts/
│   └── mkimg.sh                  mkfs.ext4 with our feature flags
│
└── docs/
    ├── PLAN.md                   this file
    └── fuse-book/                FUSE tutorial
```

Rules that follow from the Makefile:

- A new `.c` file anywhere under `src/` (except `src/fuse/` and `src/tools/`) is built into the core
  library automatically. No Makefile change is needed.
- A new file `src/tools/<name>.c` with a `main()` becomes the program `build/<mode>/<name>`.
- A new file `tests/unit/test_<name>.c` with a `main()` becomes a unit test that `make test` runs.
- Test programs and tools link against the core library only, never against libfuse.

### 2.1 Headers and their source files

Layers from top to bottom. A header may include only headers of its own layer or the layers below.

| Header | Implemented in | Main functions / contents | Section |
|---|---|---|---|
| **Common** | | | |
| `common.h` | — | standard includes, `struct fs;`, `MIN`, `MAX`, `DIV_ROUND_UP` | — |
| `log.h` | `util/log.c` | `LOG_DEBUG/INFO/WARN/ERR(fmt, ...)`, `log_init()` reads `EXT4FUSE_LOG` | — |
| `byteorder.h` | — (static inline) | `le16()`, `le32()`, `le64()`, `be32()`, `set_le16()`, `set_le32()`, `set_be32()` | conventions |
| `ext4_disk.h` | — | `struct ext4_super_block` (1024 B), `struct ext4_group_desc` (32 B), `struct ext4_inode` (256 B), `struct ext4_extent_header/idx/extent` (12 B each), `struct ext4_dir_entry_2`, `struct ext4_dir_entry_tail`, feature and flag constants, `_Static_assert` on every size | 1.1, 1.3, 1.4 |
| `jbd2_disk.h` | — | `journal_superblock_t`, `journal_header_t`, `journal_block_tag3_t`, `commit_header`, `jbd2_journal_revoke_header_t`, block types, magic `0xC03B3998` | 2.3 |
| **Block layer** | | | |
| `blockdev.h` | `block/blockdev.c` | `bdev_open(dev, path, writable)`, `bdev_close(dev)`, `bdev_read(dev, blk, buf)`, `bdev_write(dev, blk, buf)`, `bdev_read_bytes(dev, off, len, buf)`, `bdev_flush(dev)` | 1.1 |
| `bcache.h` | `block/bcache.c` | `bc_read(fs, blk, buf)`, `bc_write(fs, blk, buf)`: inside a transaction metadata goes into it (and `jnl_abort` can drop it); without one (no journal, or read-only checks) it is written home at once. Reads see transaction → checkpoint list → disk; `bc_list_*` | 2.3, 2.4 |
| `journal.h` | `jbd/journal.c`, `jbd/checkpoint.c` | `jnl_load(fs, map, n)`, `jnl_begin(fs)`, `jnl_commit(fs)`, `jnl_abort(fs)`, `jnl_checkpoint(fs)`, `jnl_quarantine_add()`, `jnl_is_quarantined()`, `jnl_unload()` | 2.3, 2.4 |
| `recovery.h` | `jbd/recovery.c` | `jnl_recover(fs, map, n, &replayed)` (scan, revoke, replay) | 2.5 |
| **Metadata layer** | | | |
| `crc32c.h` | `meta/crc32c.c` | `crc32c(seed, buf, len)` | 2.1 |
| `csum.h` | `meta/csum.c` | `csum_sb_set/verify()`, `csum_gd_set/verify()`, `csum_bitmap_set/verify()`, `csum_inode_set/verify()`, `csum_dirblk_set/verify()`, `csum_extblk_set/verify()`, fs seed and inode seed | 2.1 |
| `super.h` | `meta/super.c`, `meta/gdt.c` | `sb_load()` (validate, feature checks), `sb_restore_from_backup()`, `sb_write()`, `gdt_load()`, `gd_get(fs, g)`, `gd_dirty(fs, g)`, geometry helpers (`group_first_block()`, `group_has_super()`) | 1.1, 2.1 |
| `inode.h` | `meta/inode.c` | `inode_read(fs, ino, out)`, `inode_write(fs, tx, ino, in)`, `inode_size()`, `inode_set_size()`, `inode_is_dir()` ... | 1.1 |
| **Allocation layer** | | | |
| `bitmap.h` | `alloc/bitmap.c` | `bmp_load_block(fs, g)`, `bmp_load_inode(fs, g)` (builds UNINIT bitmaps), `bmp_test/set/clear()`, `bmp_find_zero(from)` | 1.2 |
| `alloc.h` | `alloc/ialloc.c`, `alloc/balloc.c` | `ialloc(fs, tx, parent, is_dir)`, `ifree()`, `balloc(fs, tx, goal, want, *got)`, `bfree(fs, tx, blk, len)`, quarantine of freed blocks until checkpoint | 1.2, 2.3 |
| **File layer** | | | |
| `extent.h` | `file/extent.c` | `ext_map(fs, inode, lblk, *pblk, *len)`, `ext_insert(fs, tx, inode, lblk, pblk, len)` (merge, split, depth 0 to 1), `ext_remove_from(fs, tx, inode, lblk)` | 1.3 |
| `file.h` | `file/file.c` | `file_read(fs, ino, buf, size, off)`, `file_write(fs, tx, ino, buf, size, off)`, `file_truncate(fs, tx, ino, size)`; holes read as zeros | 1.3 |
| **Directory layer** | | | |
| `dir.h` | `dir/dir.c` | `dir_lookup(fs, dir, name, *ino)`, `dir_add(fs, tx, dir, name, ino, type)` (split slack), `dir_remove(fs, tx, dir, name)` (coalesce), `dir_iterate(fs, dir, cb, arg)`, `dir_init(fs, tx, dir, parent)`, `dir_is_empty()` | 1.4 |
| **Path layer** | | | |
| `namei.h` | `path/namei.c`, `path/link.c`, `path/symlink.c`, `path/rename.c` | `namei(fs, path, *ino)`, `namei_parent(fs, path, *dir, name)`, `do_link()`, `do_unlink()`, `do_symlink()`, `do_readlink()`, `do_rename()` | 1.4 |
| **Top** | | | |
| `fs.h` | `fs/mount.c` | `struct fs` (fd, superblock, GDT, caches, journal state), `fs_mount(path, flags)` (mount sequence), `fs_unmount()` | 2.5 |
| `fsops.h` | `fs/fsops.c` | `fs_getattr()`, `fs_readdir()`, `fs_read()`, `fs_write()`, `fs_create()`, `fs_mkdir()`, `fs_rmdir()`, `fs_unlink()`, `fs_link()`, `fs_symlink()`, `fs_readlink()`, `fs_rename()`, `fs_truncate()`, `fs_chmod()`, `fs_chown()`, `fs_utimens()`, `fs_statfs()`; each one transaction | 2.3 |
| `orphan.h` | `fs/orphan.c` | `orphan_add()`, `orphan_del()`, `orphan_cleanup()`, open-inode table; in the top layer because finishing an orphan needs `file_release` | 2.5 |
| `backup.h` | `backup/backup.c` | `backup_save(fs, out_path)`, `backup_restore(backup_path, image_path)` | 2.2 |

Files without a header:

| File | Contents |
|---|---|
| `src/fuse/main.c` | `main()`: take the image path off `argv`, `fs_mount()`, `fuse_main()` |
| `src/fuse/fuse_ops.c` | `struct fuse_operations`: each callback logs, calls the matching `fs_*` function, converts the result to `struct stat` / `-errno` |
| `src/tools/ext4backup.c` | `main()`: `ext4backup save IMAGE OUT`, `ext4backup restore BACKUP IMAGE` |
| `src/tools/ext4inspect.c` | `main()`: `ext4inspect IMAGE sb|group N|inode N|extents N|dir N|block N` |

## 3. Build targets

| Target | Result |
|---|---|
| `make` | Debug build in `build/debug/`: `libext4core.a`, `ext4fuse`, one program per `src/tools/*.c`. `-O0 -g3`, AddressSanitizer and UBSan |
| `make release` | Same in `build/release/` with `-O2`, no sanitizers |
| `make test` | Build and run every `tests/unit/test_*.c` |
| `make check` | Build, create images, run every `tests/integration/*.sh` |
| `make crash` | Build, create images, run every `tests/crash/*.sh` |
| `make images` | `tests/images/base.img` (128 MiB, 4 groups) and `tests/images/small.img` (32 MiB, 1 group) |
| `make clean` | Remove `build/` |
| `make help` | List the targets |

Scripts run by `make check` and `make crash` get two environment variables: `BUILD` (the build
directory, so `$BUILD/ext4fuse` is the daemon) and `BASE_IMG` (the base image).

The daemon needs `libfuse3-dev`. Everything else (core library, tools, unit tests) builds without
it, so unit tests work on any machine with `gcc`.

## 4. Milestones

Each milestone ends with tests that pass. A later milestone does not start before the earlier one
passes its gate.

| # | Milestone | Content | Gate |
|---|---|---|---|
| M0 | Skeleton | Makefile, `log.h`, `byteorder.h`, on-disk headers with static asserts, `mkimg.sh`, unit test runner, a FUSE daemon that mounts an empty root | `make test` runs; the daemon mounts and unmounts |
| M1 | Read-only mount (1.1, 1.3, 1.4, 2.1 read side) | blockdev, crc32c, superblock and GDT validation, inode read, extent map (any depth), dir iterate and lookup, namei, readlink; FUSE `getattr`, `readdir`, `open`, `read`, `readlink`, `statfs` | Images filled with `debugfs -w`: `ls -lR` and `cmp` on every file give the same result as `debugfs`; a corrupted checksum gives `EIO` |
| M2 | Writing without journal (1.2, 1.3, 1.4, 2.1 write side) | bitmaps, inode and block allocation with goal, extent insert/remove and depth 0 to 1, dir add/remove, file write/truncate, link, unlink, symlink, mkdir, rmdir, rename, chmod, utimens; checksums on every written block | Integration tests for every operation; `e2fsck -fn` clean after each |
| M3 | Journal and checkpoint (2.3, 2.4) | block cache with pinning, transaction per operation, descriptor/commit blocks, circular log, checkpoint when the log is full and at unmount, quarantine | `debugfs -R logdump` shows our transactions; `e2fsck -fn` clean; image mounted by the Linux driver |
| M4 | Crash recovery (2.5) | PASS_SCAN/REVOKE/REPLAY, orphan list for unlink-while-open and long truncate | Crash scripts for cases A to E: after remount, `e2fsck -fn` clean and each operation fully present or fully absent |
| M5 | Backups (2.1, 2.2) | Superblock restore from backup groups at mount; `ext4backup save/restore` | Zeroed primary superblock mounts and is repaired; restored backup equals the original on all used blocks |
| M6 | Finish | Performance check, documentation, presentation demo script | Full test suite passes in release build |

M1 is the largest step: the read path is needed by everything after it. The `ext4inspect` tool is
built alongside M1 because it makes all later debugging faster.

## 5. Work split

The layers of M1 and M2 can be developed in parallel once M0 is done, because the headers in
`include/` fix the interfaces:

| Stream | Modules | Milestones |
|---|---|---|
| A: metadata, allocation, backup | `src/meta/`, `src/alloc/`, `src/backup/`, `src/tools/` | M1, M2, M5 |
| B: files, directories, paths | `src/file/`, `src/dir/`, `src/path/`, `src/fs/`, `src/fuse/` | M1, M2 |
| C: block layer, journal, recovery | `src/block/`, `src/jbd/`, `tests/crash/` | M3, M4 |

Stream C can start the journal format code (`jbd2_disk.h`, writing descriptor and commit blocks,
parsing logs written by `debugfs` or the kernel) during M1 and M2, before it is connected to the
other layers in M3.

## 6. Deviations from the presentation

- **Orphan list and FUSE (2.5, case 1).** The high-level libfuse API cannot keep an unlinked open file
  reachable: `fstat` on it reaches libfuse without a path and fails with `ESTALE` before our code runs.
  So the daemon uses libfuse's default: the file is renamed to `.fuse_hidden*` and unlinked at the last
  close. The orphan list is implemented and used by `fs_unlink`/`fs_release` (tested in
  `tests/unit/test_orphan.c`), and orphans on disk (left by Linux, or a truncate) are finished at mount.
  Using it through FUSE would need the low-level API.
- **Commit order (2.3, "Commit in pseudocode").** When the log is empty, the journal superblock
  (`s_start`, `s_sequence`) is written *before* the commit block, as JBD2 does. The slide writes it
  after the commit; a crash between the two then loses a complete transaction (`s_start = 0`).
  Found by `tests/crash/t_crash_points.sh`, case C.
- **Orphan code location.** `orphan.c` is in `src/fs/`, not `src/jbd/`, because it calls the file layer.

## 7. Open points

- Who owns which stream.
- Whether revoke records are written (stretch goal) or only parsed.
- Whether the presentation demo uses the WSL2 setup or a native Linux machine.
