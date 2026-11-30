Building and running
--------------------

Run make inside the mini folder to build both binaries (requires gcc and libfuse3 dev headers):

  make

This builds build/ext4fuse and build/ext4backup.

To create a sample 128 MB test image (calls ../scripts/mkimg.sh):

  make image

To remove build files and test.img:

  make clean

Mounting and unmounting:

  mkdir -p mnt
  ./build/ext4fuse test.img mnt
  fusermount3 -u mnt

Backup tool usage (only run when image is not mounted):

  ./build/ext4backup save test.img backup.bin
  ./build/ext4backup restore backup.bin restored.img

Simple commands to test the filesystem (once mounted on mnt):

  ls -la mnt
  df -h mnt
  mkdir mnt/testdir
  echo "hello ext4" > mnt/testdir/file.txt
  cat mnt/testdir/file.txt
  truncate -s 5 mnt/testdir/file.txt
  ln mnt/testdir/file.txt mnt/testdir/hard.txt
  ln -s file.txt mnt/testdir/sym.txt
  readlink mnt/testdir/sym.txt
  mv mnt/testdir/file.txt mnt/testdir/renamed.txt
  chmod 600 mnt/testdir/renamed.txt
  rm mnt/testdir/sym.txt mnt/testdir/hard.txt mnt/testdir/renamed.txt
  rmdir mnt/testdir

After unmounting with fusermount3 -u mnt, check that the image is still valid:

  e2fsck -fn test.img

You can also test backup and restore after unmounting:

  ./build/ext4backup save test.img backup.bin
  ./build/ext4backup restore backup.bin restored.img
  e2fsck -fn restored.img


What is implemented
-------------------

disk.c (disk I/O, superblock, bitmaps, allocation, extents):
- crc32c: computes CRC32C checksum
- bread / bwrite: reads or writes one 4 KB block from the image file.
- gd: returns pointer to a group descriptor in the GDT.
- sb_csum / gd_csum: updates superblock and group descriptor checksums.
- restore_sb: copies the backup superblock from group 1 if group 0 is corrupted and recalculates free counts.
- reload_meta: rereads the superblock and group descriptors from disk.
- fs_load: opens the image, checks magic/checksums and loads geometry and GDT.
- fs_open / fs_close: runs mount sequence (loads fs, opens/recovers journal, sets dirty flag) and clears the dirty flag on unmount.
- inode_seed: computes the checksum seed for an inode.
- iread / iwrite: reads an inode from the inode table or writes it back with updated checksum.
- isize / set_isize: reads and sets 64-bit inode file size.
- load_bitmap / store_bitmap: reads/writes block and inode bitmaps and initializes UNINIT groups when needed.
- balloc / bfree: allocates one free block near a goal or frees a contiguous range of blocks.
- ialloc / ifree: allocates a free inode (updates unused inode count) or frees an inode.
- bmap: maps a logical file block to a physical block using depth 0 or 1 extents (returns 0 for holes).
- ext_add: adds a logical->physical mapping by extending an existing extent or inserting a new one (grows to depth 1 when needed).
- ext_truncate: frees all blocks at or past a given logical block count (and frees empty leaf blocks).

journal.c (metadata transactions and recovery):
- mread / mwrite: reads/writes metadata blocks through the active transaction buffer.
- jsb_write: updates the journal superblock checksum and writes it out.
- recover: replays a committed transaction found in the journal during mount.
- jnl_open: loads journal inode 8, runs recovery if needed, and enables CSUM_V3.
- commit: flushes data, writes start marker, descriptor block, metadata copies, commit block, then checkpoints blocks home and clears the log.
- fs_done: commits on operation success or drops staged changes and reloads metadata on failure.

dir.c (linear directories and paths):
- dir_iter: loops through all valid entries in a directory and calls a callback.
- dir_lookup: finds the inode number for a filename inside a directory.
- dir_add: adds a new entry by splitting free slack space or allocating a new directory block.
- dir_remove: deletes an entry and merges its space into the previous entry (or zeros inode).
- dir_init / dir_set_parent: sets up . and .. for a new directory or updates .. after a directory moves.
- resolve / resolve_parent: resolves a full path to an inode or splits it into parent dir inode and filename.

ops.c and main.c (filesystem operations and connecting them with FUSE):
- op_getattr: returns stat attributes for a file or directory.
- op_read / op_write: reads file data (zeros for holes) or writes data and allocates blocks as needed.
- op_truncate: grows a file (updating size) or shrinks it and frees extra blocks.
- op_create / op_mkdir / op_symlink: creates regular files, directories, or fast symlinks
- op_unlink / op_rmdir: deletes files or empty directories and drops link counts / frees inodes at 0 links.
- op_rename: moves/renames files or directories and updates .. if a directory moved parents.
- op_link: creates a hard link.
- op_readlink: reads symlink target (both inline fast symlinks and block symlinks)
- op_chmod / op_chown / op_utimens: updates permissions, owner/group, and timestamps.
- main.c (x_* callbacks and main): maps FUSE callbacks (including readdir and statfs), logs results to stderr, and passes default_permissions to FUSE.

ext4backup.c (backup utility):
- save: checks the journal is clean and writes a header plus every allocated 4 KB block to a backup file.
- restore: creates a zeroed image of the original size and writes all saved blocks back.


What is not implemented
-----------------------

- Extent trees of depth > 1: only depth 0 (4 inline extents) and depth 1 (up to 4 leaf blocks) work (files needing depth 2 fail)
- Slow symlinks (60 bytes or longer) cant be created, although reading existing ones works.


Contributions
-------------

Sudeep Kalvakuntla (2023A8PS1248G):
- Disk layer, checksums, and allocation (ext4.h, disk.h, disk.c): on-disk helpers, CRC32C checksums, superblock loading and group 1 backup recovery, inode table read/write, UNINIT bitmap setup, and block/inode allocation.
- Backup utility (ext4backup.c): saving allocated blocks and restoring an image from backup.

Shaunak Hrishikesh Aghor (2023A3PS0220G):
- Directories and paths (dir.h, dir.c): linear directory iteration/lookup, adding and removing entries with checksum tails, initializing . and .., and path resolution.
- Filesystem operations and build scripts (ops.h, ops.c, Makefile, scripts/mkimg.sh): getattr, read, write, truncate, create, mkdir, unlink, rmdir, rename, link, symlink, readlink, chmod, chown, utimens, and image setup.

Shreya Baid (2023B3A70876G):
- Extent trees (disk.c): depth 0 and depth 1 extent mapping, leaf splitting, leaf checksums, and truncation.
- Journaling and FUSE integration (journal.h, journal.c, main.c, readme.txt): metadata transaction buffering, CSUM_V3 commit/checkpoint/rollback, mount-time recovery, FUSE callbacks, testing, and documentation.
