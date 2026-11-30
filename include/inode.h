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
 * Write inode ino (presentation 1.1, "Inode access"): read the inode table block,
 * replace the 256 bytes of this inode, and write the block back. The inode checksum
 * is recomputed when metadata_csum is enabled; in is not modified.
 * fs:  mounted, writable filesystem.
 * ino: 1-based inode number.
 * in:  inode contents to store.
 * Returns 0 on success or a negative errno (-EINVAL, -EROFS, -EIO, -ENOMEM).
 */
int inode_write(struct fs *fs, uint32_t ino, const struct ext4_inode *in);

/*
 * Return the 64-bit logical size in bytes of inode.
 * inode: on-disk inode structure.
 */
uint64_t inode_size(const struct ext4_inode *inode);

/*
 * Fill a new inode in memory: all zero, then mode (type and permissions), owner,
 * the four times set to now, the link count, and i_extra_isize 32 (as mkfs.ext4).
 * The caller adds an extent tree or fast-symlink data and writes the inode.
 */
void inode_init_new(struct ext4_inode *inode, uint16_t mode, uint32_t uid, uint32_t gid,
                    uint16_t links);

/*
 * Add count file system blocks (may be negative) to i_blocks, which counts
 * 512-byte units: one 4 KiB block adds 8 (presentation 1.3, "Writing"). An inode
 * with EXT4_HUGE_FILE_FL counts file system blocks instead: one block adds 1.
 * fs: filesystem (for the block size). inode: inode to update in memory.
 */
void inode_add_blocks(const struct fs *fs, struct ext4_inode *inode, int64_t count);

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
