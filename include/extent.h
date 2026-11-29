#ifndef EXT4FUSE_EXTENT_H
#define EXT4FUSE_EXTENT_H

#include "common.h"
#include "ext4_disk.h"

/*
 * Map logical block lblk of an inode to a physical block using its extent tree.
 * Reads and checksum-verifies any external extent index/leaf blocks.
 * If lblk falls in a hole or an unwritten extent (ee_len > 32768), *pblk is set to 0.
 *
 * fs:    mounted filesystem state.
 * ino:   1-based inode number (used for extent block checksum verification).
 * inode: inode structure containing the root extent tree in i_block.
 * lblk:  logical block number within the file.
 * pblk:  output physical block number (0 for hole/unwritten).
 * len:   output contiguous block count from lblk (at least 1).
 *
 * Returns 0 on success or a negative errno (-EINVAL, -EIO, -ENOMEM) on failure.
 */
int ext_map(struct fs *fs, uint32_t ino, const struct ext4_inode *inode,
            uint32_t lblk, uint64_t *pblk, uint32_t *len);

/* Entries in the root node inside i_block, and in a 4 KiB tree block (1.3). */
#define EXT_ROOT_MAX 4u
#define EXT_BLOCK_MAX 340u

/* Longest initialized extent: ee_len values above 32768 mean "unwritten". */
#define EXT_MAX_LEN 32768u

/*
 * Set up an empty extent tree in inode->i_block (header only, depth 0, max 4)
 * and set the EXTENTS flag. Used for a new file, directory or slow symlink.
 */
void ext_init_root(struct ext4_inode *inode);

/*
 * Insert the extent (lblk, len, pblk) into the extent tree of inode
 * (presentation 1.3, "Inserting an extent: merge first" and "Growing in depth").
 *   1. merge with the previous extent if it ends exactly at lblk and pblk;
 *   2. otherwise insert in sorted position;
 *   3. a full root (4 extents) becomes an index to a new leaf block (depth 1);
 *      a full leaf (340 extents) is split in two. Depth 2 is not supported.
 * New tree blocks are allocated near pblk and written with their checksum here.
 * i_blocks grows by the len data blocks and by any new tree block. inode is changed
 * in memory only (i_block, i_blocks); the caller writes it afterwards.
 *
 * len must be 1..32768 and lblk + len at most 2^32.
 * Returns 0, or a negative errno: -EINVAL (bad length or range), -EEXIST (the range
 * overlaps an existing extent), -ENOSPC (no free block, or depth 2 would be needed),
 * -ENOMEM, -EIO (corrupt tree or I/O error).
 */
int ext_insert(struct fs *fs, uint32_t ino, struct ext4_inode *inode, uint32_t lblk,
               uint32_t len, uint64_t pblk);

/*
 * Remove every mapping at or after logical block keep, and free those data blocks
 * (presentation 1.3, truncate). Leaf blocks that become empty are freed, and a
 * depth-1 tree with at most 4 extents left moves back into the root (depth 0).
 * inode is changed in memory (i_block, i_blocks); the caller writes it afterwards.
 *
 * Returns 0 or a negative errno.
 */
int ext_remove_from(struct fs *fs, uint32_t ino, struct ext4_inode *inode, uint32_t keep);

#endif
