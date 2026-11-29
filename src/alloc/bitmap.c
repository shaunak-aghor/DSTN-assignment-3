#include "bitmap.h"
#include "blockdev.h"
#include "byteorder.h"
#include "csum.h"
#include "ext4_disk.h"
#include "fs.h"
#include "log.h"
#include "super.h"

#include <string.h>

bool bmp_test(const uint8_t *bitmap, uint32_t bit)
{
    uint32_t byte = bit / 8u;
    uint8_t mask = (uint8_t)(1u << (bit % 8u));

    return (bitmap[byte] & mask) != 0u;
}

void bmp_set(uint8_t *bitmap, uint32_t bit)
{
    uint32_t byte = bit / 8u;
    uint8_t mask = (uint8_t)(1u << (bit % 8u));

    bitmap[byte] = (uint8_t)(bitmap[byte] | mask);
}

void bmp_clear(uint8_t *bitmap, uint32_t bit)
{
    uint32_t byte = bit / 8u;
    uint8_t mask = (uint8_t)(1u << (bit % 8u));

    bitmap[byte] = (uint8_t)(bitmap[byte] & (uint8_t)~mask);
}

int bmp_find_zero(const uint8_t *bitmap, uint32_t from, uint32_t to, uint32_t *out)
{
    uint32_t bit = 0;

    for (bit = from; bit < to; bit++) {
        if (!bmp_test(bitmap, bit)) {
            *out = bit;
            return 0;
        }
    }
    return -ENOSPC;
}

uint32_t group_block_count(const struct fs *fs, uint32_t g)
{
    uint64_t first = group_first_block(fs, g);
    uint64_t total = sb_blocks_count(&fs->sb);
    uint32_t per_group = le32(fs->sb.s_blocks_per_group);

    if (first + per_group > total) {
        return (uint32_t)(total - first);
    }
    return per_group;
}

/* Set every bit from start to the end of the bitmap block (bits that do not exist). */
static void mark_padding(uint8_t *buf, uint32_t start, uint32_t block_size)
{
    uint32_t bit = 0;
    uint32_t total_bits = block_size * 8u;

    for (bit = start; bit < total_bits; bit++) {
        bmp_set(buf, bit);
    }
}

/* Mark block blk as used if it lies inside group g. */
static void mark_if_in_group(const struct fs *fs, uint8_t *buf, uint32_t g, uint32_t blk)
{
    uint32_t first = group_first_block(fs, g);
    uint32_t count = group_block_count(fs, g);

    if (blk >= first && blk - first < count) {
        bmp_set(buf, blk - first);
    }
}

/*
 * Build the block bitmap of a BLOCK_UNINIT group: only the group's own metadata is
 * in use (presentation 1.1, bg_flags). Follows ext4_init_block_bitmap in the kernel.
 */
static void build_uninit_block_bitmap(const struct fs *fs, uint32_t g, uint8_t *buf)
{
    uint32_t count = group_block_count(fs, g);
    uint32_t itable = gd_inode_table(fs, g);
    uint32_t itable_blocks = le32(fs->sb.s_inodes_per_group) * fs->inode_size / fs->block_size;
    uint32_t meta_blocks = 0;
    uint32_t i = 0;

    memset(buf, 0, fs->block_size);

    /* Superblock copy, group descriptor table copy and reserved GDT blocks (2.1). */
    if (group_has_super(g)) {
        meta_blocks = 1u + gdt_block_count(fs) + le16(fs->sb.s_reserved_gdt_blocks);
        /* A corrupt count must not write past the bitmap: stop at the group end. */
        for (i = 0; i < meta_blocks && i < count; i++) {
            bmp_set(buf, i);
        }
    }

    mark_if_in_group(fs, buf, g, gd_block_bitmap(fs, g));
    mark_if_in_group(fs, buf, g, gd_inode_bitmap(fs, g));
    for (i = 0; i < itable_blocks; i++) {
        mark_if_in_group(fs, buf, g, itable + i);
    }

    /* In a short last group, the bits after the end of the device are set (1.2). */
    mark_padding(buf, count, fs->block_size);
}

int bmp_load_block(struct fs *fs, uint32_t g, uint8_t *buf)
{
    struct ext4_group_desc *gd = gd_get(fs, g);
    uint32_t len_bytes = le32(fs->sb.s_blocks_per_group) / 8u;
    uint32_t blk = 0;
    int rc = 0;

    if (gd == NULL) {
        return -EINVAL;
    }

    if ((le16(gd->bg_flags) & EXT4_BG_BLOCK_UNINIT) != 0u) {
        build_uninit_block_bitmap(fs, g, buf);
        return 0;
    }

    blk = gd_block_bitmap(fs, g);
    rc = bdev_read(&fs->dev, blk, buf);
    if (rc < 0) {
        LOG_ERR("bitmap: read of block bitmap %u (group %u) failed: %d", blk, g, rc);
        return rc;
    }
    if (fs->has_csum && !csum_block_bitmap_verify(fs->fs_seed, buf, len_bytes, gd)) {
        LOG_ERR("bitmap: checksum mismatch in block bitmap %u (group %u)", blk, g);
        return -EIO;
    }
    return 0;
}

int bmp_load_inode(struct fs *fs, uint32_t g, uint8_t *buf)
{
    struct ext4_group_desc *gd = gd_get(fs, g);
    uint32_t inodes_per_group = le32(fs->sb.s_inodes_per_group);
    uint32_t len_bytes = inodes_per_group / 8u;
    uint32_t blk = 0;
    int rc = 0;

    if (gd == NULL) {
        return -EINVAL;
    }

    if ((le16(gd->bg_flags) & EXT4_BG_INODE_UNINIT) != 0u) {
        memset(buf, 0, fs->block_size);
        mark_padding(buf, inodes_per_group, fs->block_size);
        return 0;
    }

    blk = gd_inode_bitmap(fs, g);
    rc = bdev_read(&fs->dev, blk, buf);
    if (rc < 0) {
        LOG_ERR("bitmap: read of inode bitmap %u (group %u) failed: %d", blk, g, rc);
        return rc;
    }
    if (fs->has_csum && !csum_inode_bitmap_verify(fs->fs_seed, buf, len_bytes, gd)) {
        LOG_ERR("bitmap: checksum mismatch in inode bitmap %u (group %u)", blk, g);
        return -EIO;
    }
    return 0;
}

int bmp_store_block(struct fs *fs, uint32_t g, const uint8_t *buf)
{
    struct ext4_group_desc *gd = gd_get(fs, g);
    struct ext4_group_desc saved;
    uint32_t len_bytes = le32(fs->sb.s_blocks_per_group) / 8u;
    uint32_t blk = 0;
    uint16_t flags = 0;
    int rc = 0;

    if (gd == NULL) {
        return -EINVAL;
    }
    if (fs->readonly) {
        return -EROFS;
    }
    saved = *gd;

    blk = gd_block_bitmap(fs, g);
    rc = bdev_write(&fs->dev, blk, buf);
    if (rc < 0) {
        LOG_ERR("bitmap: write of block bitmap %u (group %u) failed: %d", blk, g, rc);
        return rc;
    }

    /* The bitmap now exists on disk, so the group is no longer BLOCK_UNINIT. */
    flags = le16(gd->bg_flags);
    flags = (uint16_t)(flags & ~EXT4_BG_BLOCK_UNINIT);
    set_le16(&gd->bg_flags, flags);
    if (fs->has_csum) {
        csum_block_bitmap_set(fs->fs_seed, buf, len_bytes, gd);
    }
    rc = gd_write(fs, g);
    if (rc < 0) {
        /* Leave the in-memory descriptor as it was (AGENTS.md, section 5). */
        *gd = saved;
    }
    return rc;
}

int bmp_store_inode(struct fs *fs, uint32_t g, const uint8_t *buf)
{
    struct ext4_group_desc *gd = gd_get(fs, g);
    struct ext4_group_desc saved;
    uint32_t len_bytes = le32(fs->sb.s_inodes_per_group) / 8u;
    uint32_t blk = 0;
    uint16_t flags = 0;
    int rc = 0;

    if (gd == NULL) {
        return -EINVAL;
    }
    if (fs->readonly) {
        return -EROFS;
    }
    saved = *gd;

    blk = gd_inode_bitmap(fs, g);
    rc = bdev_write(&fs->dev, blk, buf);
    if (rc < 0) {
        LOG_ERR("bitmap: write of inode bitmap %u (group %u) failed: %d", blk, g, rc);
        return rc;
    }

    flags = le16(gd->bg_flags);
    flags = (uint16_t)(flags & ~EXT4_BG_INODE_UNINIT);
    set_le16(&gd->bg_flags, flags);
    if (fs->has_csum) {
        csum_inode_bitmap_set(fs->fs_seed, buf, len_bytes, gd);
    }
    rc = gd_write(fs, g);
    if (rc < 0) {
        *gd = saved;
    }
    return rc;
}
