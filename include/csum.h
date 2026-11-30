#ifndef EXT4FUSE_CSUM_H
#define EXT4FUSE_CSUM_H

#include "ext4_disk.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Compute the filesystem-wide CRC32C seed from the 16-byte superblcok UUID
uint32_t csum_fs_seed(const uint8_t uuid[16]);

// compute the per-inode CRC32C seed from the fs seed, inode number, and generation
uint32_t csum_inode_seed(uint32_t fs_seed, uint32_t ino, uint32_t gen);

// Compute and store s_checksum in sb.
void csum_sb_set(struct ext4_super_block *sb);

// Verify s_checksum in sb
bool csum_sb_verify(const struct ext4_super_block *sb);

// Compute and store bg_checksum (low 16 bits) in gd.
void csum_gd_set(uint32_t fs_seed, uint32_t group, struct ext4_group_desc *gd);

// verify bg_checksum in gd
bool csum_gd_verify(uint32_t fs_seed, uint32_t group, const struct ext4_group_desc *gd);

// Compute and store the block bitmap checksum (low 16 bits) in gd.
void csum_block_bitmap_set(uint32_t fs_seed, const uint8_t *bitmap, size_t len_bytes,
                           struct ext4_group_desc *gd);

// Verify the block bitmap checksum against gd->bg_block_bitmap_csum_lo
bool csum_block_bitmap_verify(uint32_t fs_seed, const uint8_t *bitmap, size_t len_bytes,
                              const struct ext4_group_desc *gd);

// Compute and store the inode bitmap checksum (low 16 bits) in gd.
void csum_inode_bitmap_set(uint32_t fs_seed, const uint8_t *bitmap, size_t len_bytes,
                           struct ext4_group_desc *gd);

// verify the inode bitmap checksum against gd->bg_inode_bitmap_csum_lo
bool csum_inode_bitmap_verify(uint32_t fs_seed, const uint8_t *bitmap, size_t len_bytes,
                              const struct ext4_group_desc *gd);

// Compute and store i_checksum_lo and i_checksum_hi in inode.
void csum_inode_set(uint32_t fs_seed, uint32_t ino, struct ext4_inode *inode);

// verify i_checksum_lo and i_checksum_hi in inode
bool csum_inode_verify(uint32_t fs_seed, uint32_t ino, const struct ext4_inode *inode);

// Compute and write the ext4_dir_entry_tail checksum at the end of a directory block
int csum_dirblk_set(uint32_t inode_seed, uint8_t *blk, size_t block_size);

// verify the ext4_dir_entry_tail fields and checksum at the end of a directory block
bool csum_dirblk_verify(uint32_t inode_seed, const uint8_t *blk, size_t block_size);

// compute and write the 4-byte checksum tail of an external extent tree block
int csum_extblk_set(uint32_t inode_seed, uint8_t *blk, size_t block_size);

// verify the 4-byte checksum tail of an external extent tree block
bool csum_extblk_verify(uint32_t inode_seed, const uint8_t *blk, size_t block_size);

#endif
