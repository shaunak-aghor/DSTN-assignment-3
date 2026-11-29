#ifndef EXT4FUSE_BITMAP_H
#define EXT4FUSE_BITMAP_H

#include "common.h"

/*
 * Block and inode bitmaps (presentation 1.2, "Bitmap bits map to blocks and inodes").
 * Bit i of the block bitmap of group g is block group_first_block(g) + i.
 * Bit i of the inode bitmap of group g is inode g * s_inodes_per_group + i + 1.
 * A bitmap buffer is always one block (fs->block_size bytes).
 */

/* Return true if bit is set in bitmap. */
bool bmp_test(const uint8_t *bitmap, uint32_t bit);

/* Set bit in bitmap (mark as used). */
void bmp_set(uint8_t *bitmap, uint32_t bit);

/* Clear bit in bitmap (mark as free). */
void bmp_clear(uint8_t *bitmap, uint32_t bit);

/*
 * Find the first 0 bit in bitmap at a position from <= i < to.
 * Returns 0 and stores the position in *out, or -ENOSPC if every bit is set.
 */
int bmp_find_zero(const uint8_t *bitmap, uint32_t from, uint32_t to, uint32_t *out);

/*
 * Read the block bitmap of group g into buf (fs->block_size bytes) and verify its
 * checksum. A group with BLOCK_UNINIT has no bitmap on disk yet: it is built in
 * memory with the group's own metadata (superblock and GDT copy, bitmaps, inode
 * table) marked as used.
 * Returns 0 on success, -EIO on a checksum mismatch, or another negative errno.
 */
int bmp_load_block(struct fs *fs, uint32_t g, uint8_t *buf);

/*
 * Read the inode bitmap of group g into buf and verify its checksum. A group with
 * INODE_UNINIT gets an all-free bitmap built in memory.
 * Returns 0 on success, -EIO on a checksum mismatch, or another negative errno.
 */
int bmp_load_inode(struct fs *fs, uint32_t g, uint8_t *buf);

/*
 * Write the block bitmap of group g from buf: store its checksum in the group
 * descriptor, write the bitmap block, clear BLOCK_UNINIT, and write the descriptor.
 * Free counts are not changed here; the allocator updates them (1.2).
 * Returns 0 on success or a negative errno.
 */
int bmp_store_block(struct fs *fs, uint32_t g, const uint8_t *buf);

/*
 * Write the inode bitmap of group g from buf, like bmp_store_block; clears INODE_UNINIT.
 * Returns 0 on success or a negative errno.
 */
int bmp_store_inode(struct fs *fs, uint32_t g, const uint8_t *buf);

/* Number of blocks that belong to group g (the last group can be shorter). */
uint32_t group_block_count(const struct fs *fs, uint32_t g);

#endif
