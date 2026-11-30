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

/*
 * Find a valid sparse-super backup, restore the primary GDT and superblock, and
 * recompute free counts from the group bitmaps. The image must be writable.
 * Returns 0 on success or a negative errno.
 */
int sb_restore_from_backup(struct fs *fs);

/*
 * Write fs->sb back to byte 1024 of the image, with a new checksum if metadata_csum
 * is enabled. Only the primary copy is written; backup copies are updated only by
 * mkfs, resize2fs and e2fsck (presentation 2.1).
 * fs: mounted, writable filesystem.
 * Returns 0 on success or a negative errno.
 */
int sb_write(struct fs *fs);

/*
 * Load all group descriptors from the block after the superblock into fs->gd
 * and verify each descriptor's checksum when metadata_csum is enabled.
 * fs: filesystem state with superblock already loaded via sb_load().
 * Returns 0 on success or a negative errno (-ENOMEM, -EIO) on failure.
 */
int gdt_load(struct fs *fs);

/*
 * Load and verify the GDT copy following backup group backup_group's superblock.
 * Returns 0 on success or a negative errno.
 */
int gdt_load_backup(struct fs *fs, uint32_t backup_group);

/*
 * Free the in-memory group descriptor table in fs->gd.
 * fs: filesystem state.
 */
void gdt_free(struct fs *fs);

/*
 * Return a pointer to the group descriptor for group, or NULL if out of range.
 * fs:    filesystem state with GDT loaded.
 * group: 0-based block group index.
 */
struct ext4_group_desc *gd_get(const struct fs *fs, uint32_t group);

/*
 * Return the block bitmap block number for group (0 if group is invalid).
 * fs:    filesystem state with GDT loaded.
 * group: 0-based block group index.
 */
uint32_t gd_block_bitmap(const struct fs *fs, uint32_t group);

/*
 * Return the inode bitmap block number for group (0 if group is invalid).
 * fs:    filesystem state with GDT loaded.
 * group: 0-based block group index.
 */
uint32_t gd_inode_bitmap(const struct fs *fs, uint32_t group);

/*
 * Return the inode table start block number for group (0 if group is invalid).
 * fs:    filesystem state with GDT loaded.
 * group: 0-based block group index.
 */
uint32_t gd_inode_table(const struct fs *fs, uint32_t group);

/*
 * Return the first block number of block group g.
 * fs:    filesystem state with superblock loaded.
 * group: 0-based block group index.
 */
uint32_t group_first_block(const struct fs *fs, uint32_t group);

/*
 * Return true if block group g holds a superblock and GDT copy under sparse_super
 * (groups 0, 1, and powers of 3, 5, and 7).
 * group: 0-based block group index.
 */
bool group_has_super(uint32_t group);

/*
 * Write the in-memory descriptor of group (fs->gd[group]) to the primary group
 * descriptor table, with a new descriptor checksum if metadata_csum is enabled.
 * fs: mounted, writable filesystem. group: 0-based block group index.
 * Returns 0 on success or a negative errno.
 */
int gd_write(struct fs *fs, uint32_t group);

/*
 * Write all verified in-memory group descriptors to the primary GDT, refreshing
 * descriptor checksums when enabled.
 */
int gdt_write_all(struct fs *fs);

/*
 * Return the number of blocks that the group descriptor table occupies.
 * fs: filesystem state with superblock loaded.
 */
uint32_t gdt_block_count(const struct fs *fs);

#endif
