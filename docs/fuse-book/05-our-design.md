# 5. Our program: ext4 on an image file

## 5.1 The whole picture

```
 terminal B: ls, cat, cp, mkdir, rm, ln, mv        terminal A: ./build/debug/ext4fuse disk.img mnt -f -s
        |                                                  |
        v                                                  v
      VFS --- fuse module --- /dev/fuse --- libfuse --- src/fuse/ops.c        (FUSE glue)
                                                           |
                                                    path layer      namei, links     (1.4)
                                                    directory layer find/add/remove   (1.4)
                                                    file layer      extents, rw       (1.3)
                                                    allocation      bitmaps           (1.2)
                                                    metadata        sb, gdt, inode,   (1.1, 2.1)
                                                                    CRC32C
                                                    block layer     read/write block, (2.3, 2.4)
                                                                    journal
                                                           |
                                                       disk.img  (pread / pwrite)
```

Only `src/fuse/` includes `<fuse.h>`. Everything below it is plain C, called through `include/`
headers. So the layers can be tested **without mounting**: a test program links against them and
calls `fs_mount`, `dir_add`, `ext_map` directly.

## 5.2 Creating an image

We create images with the real `mkfs.ext4`, with the features that we do not support turned off
(presentation, "Feature set"):

```console
$ truncate -s 128M disk.img
$ mkfs.ext4 -q -F -b 4096 -I 256 -g 8192 -N 8192 -L dstn \
    -O ^dir_index,^flex_bg,^64bit,^resize_inode,^ext_attr,^orphan_file,^inline_data,^fast_commit,^metadata_csum_seed \
    -E lazy_itable_init=0,lazy_journal_init=0 disk.img
```

| Option | Why |
|---|---|
| `truncate -s 128M` | Sparse file; uses no disk space until written |
| `-b 4096 -I 256` | Block size B = 4096, inode size 256 |
| `-g 8192` | 8192 blocks per group, so 128 MiB has **4 groups**. Then there are backup groups (1 and 3) to test Section 2.1 |
| `-N 8192` | 8192 inodes, 2048 per group |
| `-O ^...` | Disable the features listed as "not supported" |
| `-E lazy_...=0` | Write inode tables and journal fully now, not later in the background |

Check the result:

```console
$ dumpe2fs -h disk.img | grep -E 'features|Blocks per group|Inodes per group'
Filesystem features:      has_journal filetype extent sparse_super large_file huge_file dir_nlink extra_isize metadata_csum
Blocks per group:         8192
Inodes per group:         2048
$ dumpe2fs disk.img | grep -E '^Group|superblock at'
Group 0: (Blocks 0-8191) csum 0x7374 [ITABLE_ZEROED]
  Primary superblock at 0, Group descriptors at 1-1
Group 1: (Blocks 8192-16383) csum 0xa2be [INODE_UNINIT, BLOCK_UNINIT, ITABLE_ZEROED]
  Backup superblock at 8192, Group descriptors at 8193-8193
Group 2: (Blocks 16384-24575) csum 0x865a [INODE_UNINIT, ITABLE_ZEROED]
Group 3: (Blocks 24576-32767) csum 0x53b1 [INODE_UNINIT, ITABLE_ZEROED]
  Backup superblock at 24576, Group descriptors at 24577-24577
```

The `INODE_UNINIT` and `BLOCK_UNINIT` flags are visible here: our allocator must handle them
(presentation, Section 1.2).

## 5.3 What happens at mount

`./build/debug/ext4fuse disk.img mnt -f -s` runs the mount sequence of Section 2.5 in `main`,
**before** `fuse_main`:

1. Open `disk.img` with `O_RDWR`.
2. Read and validate the superblock at byte 1024. If it is invalid, restore it from a backup group.
3. Load and verify the group descriptors.
4. If the journal superblock has `s_start != 0`, replay the journal.
5. Process the orphan list.
6. Call `fuse_main`. From here on, the kernel sends requests.

If any step fails, the program prints the reason and exits **without mounting**. A broken image is
never exposed to programs.

## 5.4 Offline tools

Some features are not file operations, so they are separate commands that share the same library:

| Command | Purpose | Presentation |
|---|---|---|
| `ext4fuse IMAGE MNT [opts]` | The FUSE daemon | all |
| `ext4backup save IMAGE OUT` | Bitmap-guided backup | 2.2 |
| `ext4backup restore BACKUP IMAGE` | Restore a backup | 2.2 |
| `ext4inspect IMAGE ...` | Print our own view of a superblock, group, inode or extent tree, to compare with `debugfs` | debugging |

**Rule: never run any tool on an image while it is mounted.** Not `debugfs`, not `e2fsck`, not
`ext4backup`. Two programs that write the same image at the same time corrupt it. Unmount first.
