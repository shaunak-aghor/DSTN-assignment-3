#ifndef EXT4FUSE_INODE_H
#define EXT4FUSE_INODE_H

#include "common.h"
#include "ext4_disk.h"

/* Read inode ino from disk, verify its cheksum when metadata_csum is enabled */
int inode_read(struct fs *fs, uint32_t ino, struct ext4_inode *out);

/* write inode ino: read the inode table block, replace the 256 bytes of this inode */
int inode_write(struct fs *fs, uint32_t ino, const struct ext4_inode *in);

/* Return the 64-bit logical size in bytes of inode. */
uint64_t inode_size(const struct ext4_inode *inode);

/* fill a new inode in memory */
void inode_init_new(struct ext4_inode *inode, uint16_t mode, uint32_t uid, uint32_t gid,
                    uint16_t links);

/* add count file system blocks (may be negative) to i_blocks */
void inode_add_blocks(const struct fs *fs, struct ext4_inode *inode, int64_t count);

/* Return true if inode is a directory (S_IFDIR). */
bool inode_is_dir(const struct ext4_inode *inode);

/* Return true if inode is a regular file (S_IFREG). */
bool inode_is_reg(const struct ext4_inode *inode);

/* Return true if inode is a symbolic link (S_IFLNK). */
bool inode_is_symlink(const struct ext4_inode *inode);

/* Return true if inode uses an extent tree (EXT4_EXTENTS_FL). */
bool inode_uses_extents(const struct ext4_inode *inode);

#endif
