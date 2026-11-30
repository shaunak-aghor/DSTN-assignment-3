#ifndef EXT4FUSE_EXTENT_H
#define EXT4FUSE_EXTENT_H

#include "common.h"
#include "ext4_disk.h"

/* map logical block lblk of an inode to a physical block using its extent tree */
int ext_map(struct fs *fs, uint32_t ino, const struct ext4_inode *inode,
            uint32_t lblk, uint64_t *pblk, uint32_t *len);

/* Entries in the root node inside i_block, and in a 4 KiB tree block. */
#define EXT_ROOT_MAX 4u
#define EXT_BLOCK_MAX 340u

/* Longest initalized extent: ee_len values above 32768 mean "unwritten". */
#define EXT_MAX_LEN 32768u

/* set up an empty extent tree in inode->i_block (header only, depth 0 */
void ext_init_root(struct ext4_inode *inode);

/* insert the extent (lblk, len, pblk) into the extent tree of inode */
int ext_insert(struct fs *fs, uint32_t ino, struct ext4_inode *inode, uint32_t lblk,
               uint32_t len, uint64_t pblk);

/* remove every mapping at or after logical block keep, and free those data blocks */
int ext_remove_from(struct fs *fs, uint32_t ino, struct ext4_inode *inode, uint32_t keep);

#endif
