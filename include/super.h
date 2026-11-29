#ifndef EXT4FUSE_SUPER_H
#define EXT4FUSE_SUPER_H

#include "common.h"
#include "ext4_disk.h"

#define EXT4_SUPPORTED_INCOMPAT \
    (EXT4_FEATURE_INCOMPAT_FILETYPE | \
     EXT4_FEATURE_INCOMPAT_RECOVER | \
     EXT4_FEATURE_INCOMPAT_EXTENTS)

#define EXT4_SUPPORTED_RO_COMPAT \
    (EXT4_FEATURE_RO_COMPAT_SPARSE_SUPER | \
     EXT4_FEATURE_RO_COMPAT_LARGE_FILE | \
     EXT4_FEATURE_RO_COMPAT_HUGE_FILE | \
     EXT4_FEATURE_RO_COMPAT_DIR_NLINK | \
     EXT4_FEATURE_RO_COMPAT_EXTRA_ISIZE | \
     EXT4_FEATURE_RO_COMPAT_METADATA_CSUM)

/*
 * Return the 64-bit total block count from s_blocks_count_lo and s_blocks_count_hi.
 * sb: superblock to read from.
 */
uint64_t sb_blocks_count(const struct ext4_super_block *sb);

/*
 * Return the 64-bit free block count from s_free_blocks_count_lo and s_free_blocks_count_hi.
 * sb: superblock to read from.
 */
uint64_t sb_free_blocks_count(const struct ext4_super_block *sb);

/*
 * Return the 64-bit reserved block count from s_r_blocks_count_lo and s_r_blocks_count_hi.
 * sb: superblock to read from.
 */
uint64_t sb_r_blocks_count(const struct ext4_super_block *sb);

/*
 * Update s_free_blocks_count_lo and s_free_blocks_count_hi in sb.
 * sb:    superblock to update.
 * count: new 64-bit free block count.
 */
void sb_set_free_blocks_count(struct ext4_super_block *sb, uint64_t count);

/*
 * Read the superblock at byte offset 1024, validate magic, geometry, inode size,
 * features, and checksum, and populate fs->sb, geometry fields, and fs->readonly.
 * fs: mounted filesystem state with fs->dev already open.
 * Returns 0 on success or a negative errno (-EINVAL, -ENOTSUP, -EIO) on failure.
 */
int sb_load(struct fs *fs);

#endif
