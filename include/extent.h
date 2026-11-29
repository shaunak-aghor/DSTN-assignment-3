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

#endif
