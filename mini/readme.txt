This is a basic userspace ext4 filesystem using FUSE (libfuse3). It works directly on an ext4 image file made with mkfs.ext4 and tries to keep it valid enough for e2fsck. We also have a small backup tool ext4backup that dumps allocated blocks and can rebuild an image from that dump.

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

The filesystem is split into low-level disk/allocation/extent code, a simple JBD2 journal layer, linear directory handling, file/dir operations, and FUSE callbacks. Checksums (CRC32C) are verified/updated on metadata, and if the primary superblock is broken it tries to recover from group 1 backup. Each mutating FUSE operation runs inside one journal transaction and checkpoints right away.

disk.c (disk I/O, superblock, bitmaps, allocation, extents):
- crc32c: computes CRC32C checksum bit by bit (no final invert, matching ext4).
- bread / bwrite: reads or writes one 4 KB block from the image file.
- gd: returns pointer to a group descriptor in the cached GDT.
- sb_csum / gd_csum: updates superblock and group descriptor checksums.
- restore_sb: copies the backup superblock from group 1 if group 0 is corrupted and recalculates free counts.
- reload_meta: rereads the superblock and group descriptors from disk.
- fs_load: opens the image, checks magic/checksums and loads geometry and GDT.
- fs_open / fs_close: runs mount sequence (loads fs, opens/recovers journal, sets dirty flag) and clears dirty flag on unmount.
- inode_seed: computes the checksum seed for an inode.
- iread / iwrite: reads an inode from the inode table or writes it back with updated checksum.
- isize / set_isize: reads and sets 64-bit inode file size.
- load_bitmap / store_bitmap: reads/writes block and inode bitmaps and initializes UNINIT groups when needed.
- balloc / bfree: allocates one free block near a goal or frees a contiguous range of blocks.
- ialloc / ifree: allocates a free inode (updates unused inode count) or frees an inode.
- bmap: maps a logical file block to a physical block using inline extents (returns 0 on holes).
- ext_add: adds a logical->physical mapping by extending an existing extent or inserting a new one.
- ext_truncate: frees all blocks at or past a given logical block count.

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

ops.c and main.c (filesystem operations and FUSE glue):
- op_getattr: returns stat attributes for a file or directory.
- op_read / op_write: reads file data (zeros for holes) or writes data and allocates blocks as needed.
- op_truncate: grows a file (updating size) or shrinks it and frees extra blocks.
- op_create / op_mkdir / op_symlink: creates regular files, directories, or fast symlinks.
- op_unlink / op_rmdir: deletes files or empty directories and drops link counts / frees inodes at 0 links.
- op_rename: moves/renames files or directories and updates .. if a directory moved parents.
- op_link: creates a hard link.
- op_readlink: reads symlink target (both inline fast symlinks and block symlinks).
- op_chmod / op_chown / op_utimens: updates permissions, owner/group, and timestamps.
- main.c (x_* callbacks and main): maps FUSE callbacks (including readdir and statfs), logs results to stderr, and passes -s (single threaded) and default_permissions to FUSE.

ext4backup.c (backup utility):
- save: checks the journal is clean and writes a header plus every allocated 4 KB block to a backup file.
- restore: creates a zeroed image of the original size and writes all saved blocks back.


What is not implemented
-----------------------

- Extent trees of depth > 0: only the 4 inline extents inside the inode work (files needing more than 4 extents fail with EFBIG).
- Slow symlinks (60 bytes or longer) cant be created (returns ENAMETOOLONG), though reading existing ones works.
- Hashed directories (dir_index / htree): only linear directory scanning is supported.
- Multi-transaction journal ring / wrap-around / revoke records: journal only holds one transaction at a time, clears after checkpoint, and assumes single-threaded FUSE ops.
- Replaying dirty Linux or debugfs journals (different journal format/options aren't handled).
- Orphan inode list: relies on FUSE's hidden rename when unlinking an open file.
- Rename flags like RENAME_NOREPLACE and RENAME_EXCHANGE, plus checking if a directory is moved into its own subdirectory.
- Updating backup superblocks on changes, rebuilding a corrupted GDT, or recovering if group 1 superblock is also dead.
- Extra timestamps beyond 2038 (ext4 nanosecond/extra bits for high epoch).
- Extended attributes (xattrs), ACLs, inline_data, flex_bg, 64bit blocks (> 16 TB), block sizes other than 4 KB, or inode sizes other than 256 bytes.
- Multithreading or locking (runs single-threaded with -s).
