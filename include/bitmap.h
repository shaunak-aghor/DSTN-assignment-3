#ifndef EXT4FUSE_BITMAP_H
#define EXT4FUSE_BITMAP_H

#include "common.h"

/* block and inode bitmaps */

/* Return true if bit is set in bitmap. */
bool bmp_test(const uint8_t *bitmap, uint32_t bit);

/* Set bit in bitmap (mark as used). */
void bmp_set(uint8_t *bitmap, uint32_t bit);

/* Clear bit in bitmap (mark as free). */
void bmp_clear(uint8_t *bitmap, uint32_t bit);

/* Find the first 0 bit in bitmap at a position from <= i < */
int bmp_find_zero(const uint8_t *bitmap, uint32_t from, uint32_t to, uint32_t *out);

/* read the block bitmap of group g into buf */
int bmp_load_block(struct fs *fs, uint32_t g, uint8_t *buf);

/* Read the inode bitmap of group g into buf and verify its checksum */
int bmp_load_inode(struct fs *fs, uint32_t g, uint8_t *buf);

/* write the block bitmap of group g from buf */
int bmp_store_block(struct fs *fs, uint32_t g, const uint8_t *buf);

/* write the inode bitmap of group g from buf, like bmp_store_block; clears INODE_UNINIT */
int bmp_store_inode(struct fs *fs, uint32_t g, const uint8_t *buf);

/* Number of blocks that belong to group g (the last group can be shorter). */
uint32_t group_block_count(const struct fs *fs, uint32_t g);

#endif
