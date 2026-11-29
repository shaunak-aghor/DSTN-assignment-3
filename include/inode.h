#ifndef EXT4FUSE_INODE_H
#define EXT4FUSE_INODE_H

#include "common.h"
#include "ext4_disk.h"

/*
 * Read inode ino from disk, verify its checksum when metadata_csum is enabled,
 * and store the result in out.
 * fs:  filesystem state with superblock and GDT loaded.
 * ino: 1-based inode number.
 * out: destination inode buffer.
 * Returns 0 on success or a negative errno (-EINVAL, -EIO) on failure.
 */
int inode_read(struct fs *fs, uint32_t ino, struct ext4_inode *out);

/*
 * Return the 64-bit logical size in bytes of inode.
 * inode: on-disk inode structure.
 */
uint64_t inode_size(const struct ext4_inode *inode);

/*
 * Return true if inode is a directory (S_IFDIR).
 * inode: on-disk inode structure.
 */
bool inode_is_dir(const struct ext4_inode *inode);

/*
 * Return true if inode is a regular file (S_IFREG).
 * inode: on-disk inode structure.
 */
bool inode_is_reg(const struct ext4_inode *inode);

/*
 * Return true if inode is a symbolic link (S_IFLNK).
 * inode: on-disk inode structure.
 */
bool inode_is_symlink(const struct ext4_inode *inode);

/*
 * Return true if inode uses an extent tree (EXT4_EXTENTS_FL).
 * inode: on-disk inode structure.
 */
bool inode_uses_extents(const struct ext4_inode *inode);

#endif
