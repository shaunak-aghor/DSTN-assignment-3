#ifndef EXT4FUSE_CSUM_H
#define EXT4FUSE_CSUM_H

#include "ext4_disk.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Compute the filesystem-wide CRC32C seed from the 16-byte superblock UUID.
 * uuid: 16-byte s_uuid from struct ext4_super_block.
 * Returns the fs seed.
 */
uint32_t csum_fs_seed(const uint8_t uuid[16]);

/*
 * Compute the per-inode CRC32C seed from the fs seed, inode number, and generation.
 * fs_seed: seed returned by csum_fs_seed().
 * ino:     1-based inode number.
 * gen:     inode i_generation value (host order).
 * Returns the inode seed.
 */
uint32_t csum_inode_seed(uint32_t fs_seed, uint32_t ino, uint32_t gen);

/*
 * Compute and store s_checksum in sb.
 * sb: superblock structure to update.
 */
void csum_sb_set(struct ext4_super_block *sb);

/*
 * Verify s_checksum in sb.
 * sb: superblock structure to check.
 * Returns true if the stored checksum matches, false otherwise.
 */
bool csum_sb_verify(const struct ext4_super_block *sb);

/*
 * Compute and store bg_checksum (low 16 bits) in gd.
 * fs_seed: filesystem seed from csum_fs_seed().
 * group:   0-based block group index.
 * gd:      group descriptor to update.
 */
void csum_gd_set(uint32_t fs_seed, uint32_t group, struct ext4_group_desc *gd);

/*
 * Verify bg_checksum in gd.
 * fs_seed: filesystem seed from csum_fs_seed().
 * group:   0-based block group index.
 * gd:      group descriptor to check.
 * Returns true if the stored checksum matches, false otherwise.
 */
bool csum_gd_verify(uint32_t fs_seed, uint32_t group, const struct ext4_group_desc *gd);

/*
 * Compute and store the block bitmap checksum (low 16 bits) in gd.
 * fs_seed:   filesystem seed from csum_fs_seed().
 * bitmap:    block bitmap bytes.
 * len_bytes: number of active bitmap bytes (blocks_per_group / 8).
 * gd:        group descriptor whose bg_block_bitmap_csum_lo is updated.
 */
void csum_block_bitmap_set(uint32_t fs_seed, const uint8_t *bitmap, size_t len_bytes,
                           struct ext4_group_desc *gd);

/*
 * Verify the block bitmap checksum against gd->bg_block_bitmap_csum_lo.
 * fs_seed:   filesystem seed from csum_fs_seed().
 * bitmap:    block bitmap bytes.
 * len_bytes: number of active bitmap bytes (blocks_per_group / 8).
 * gd:        group descriptor to check against.
 * Returns true if the stored checksum matches, false otherwise.
 */
bool csum_block_bitmap_verify(uint32_t fs_seed, const uint8_t *bitmap, size_t len_bytes,
                              const struct ext4_group_desc *gd);

/*
 * Compute and store the inode bitmap checksum (low 16 bits) in gd.
 * fs_seed:   filesystem seed from csum_fs_seed().
 * bitmap:    inode bitmap bytes.
 * len_bytes: number of active bitmap bytes (inodes_per_group / 8).
 * gd:        group descriptor whose bg_inode_bitmap_csum_lo is updated.
 */
void csum_inode_bitmap_set(uint32_t fs_seed, const uint8_t *bitmap, size_t len_bytes,
                           struct ext4_group_desc *gd);

/*
 * Verify the inode bitmap checksum against gd->bg_inode_bitmap_csum_lo.
 * fs_seed:   filesystem seed from csum_fs_seed().
 * bitmap:    inode bitmap bytes.
 * len_bytes: number of active bitmap bytes (inodes_per_group / 8).
 * gd:        group descriptor to check against.
 * Returns true if the stored checksum matches, false otherwise.
 */
bool csum_inode_bitmap_verify(uint32_t fs_seed, const uint8_t *bitmap, size_t len_bytes,
                              const struct ext4_group_desc *gd);

/*
 * Compute and store i_checksum_lo and i_checksum_hi in inode.
 * fs_seed: filesystem seed from csum_fs_seed().
 * ino:     1-based inode number.
 * inode:   inode structure (256 bytes) to update.
 */
void csum_inode_set(uint32_t fs_seed, uint32_t ino, struct ext4_inode *inode);

/*
 * Verify i_checksum_lo and i_checksum_hi in inode.
 * fs_seed: filesystem seed from csum_fs_seed().
 * ino:     1-based inode number.
 * inode:   inode structure (256 bytes) to check.
 * Returns true if the stored checksum matches, false otherwise.
 */
bool csum_inode_verify(uint32_t fs_seed, uint32_t ino, const struct ext4_inode *inode);

/*
 * Compute and write the ext4_dir_entry_tail checksum at the end of a directory block.
 * inode_seed: seed for the directory inode from csum_inode_seed().
 * blk:        directory block buffer of size block_size.
 * block_size: filesystem block size in bytes.
 * Returns 0 on success or -EINVAL if block_size is too small.
 */
int csum_dirblk_set(uint32_t inode_seed, uint8_t *blk, size_t block_size);

/*
 * Verify the ext4_dir_entry_tail fields and checksum at the end of a directory block.
 * inode_seed: seed for the directory inode from csum_inode_seed().
 * blk:        directory block buffer of size block_size.
 * block_size: filesystem block size in bytes.
 * Returns true if the tail header and checksum are valid, false otherwise.
 */
bool csum_dirblk_verify(uint32_t inode_seed, const uint8_t *blk, size_t block_size);

/*
 * Compute and write the 4-byte checksum tail of an external extent tree block.
 * inode_seed: seed for the owning inode from csum_inode_seed().
 * blk:        extent tree block buffer of size block_size.
 * block_size: filesystem block size in bytes.
 * Returns 0 on success or -EINVAL if the header/tail bounds are invalid.
 */
int csum_extblk_set(uint32_t inode_seed, uint8_t *blk, size_t block_size);

/*
 * Verify the 4-byte checksum tail of an external extent tree block.
 * inode_seed: seed for the owning inode from csum_inode_seed().
 * blk:        extent tree block buffer of size block_size.
 * block_size: filesystem block size in bytes.
 * Returns true if the checksum matches, false otherwise.
 */
bool csum_extblk_verify(uint32_t inode_seed, const uint8_t *blk, size_t block_size);

#endif
