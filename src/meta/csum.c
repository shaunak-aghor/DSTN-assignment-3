#include "csum.h"
#include "byteorder.h"
#include "common.h"
#include "crc32c.h"

#include <string.h>

uint32_t csum_fs_seed(const uint8_t uuid[16])
{
    return crc32c(~0u, uuid, 16);
}

uint32_t csum_inode_seed(uint32_t fs_seed, uint32_t ino, uint32_t gen)
{
    uint8_t buf[8];
    uint32_t seed = 0;

    set_le32(buf, ino);
    set_le32(buf + 4, gen);
    seed = crc32c(fs_seed, buf, 4);
    seed = crc32c(seed, buf + 4, 4);
    return seed;
}

static uint32_t csum_sb_compute(const struct ext4_super_block *sb)
{
    size_t len = offsetof(struct ext4_super_block, s_checksum);

    return crc32c(~0u, sb, len);
}

void csum_sb_set(struct ext4_super_block *sb)
{
    uint32_t crc = csum_sb_compute(sb);

    set_le32(&sb->s_checksum, crc);
}

bool csum_sb_verify(const struct ext4_super_block *sb)
{
    uint32_t expected = csum_sb_compute(sb);
    uint32_t stored = le32(sb->s_checksum);

    return expected == stored;
}

static uint16_t csum_gd_compute(uint32_t fs_seed, uint32_t group,
                                const struct ext4_group_desc *gd)
{
    uint8_t grp_le[4];
    uint8_t zero_csum[2] = {0, 0};
    size_t prefix_len = offsetof(struct ext4_group_desc, bg_checksum);
    uint32_t crc = 0;

    set_le32(grp_le, group);
    crc = crc32c(fs_seed, grp_le, sizeof(grp_le));
    crc = crc32c(crc, gd, prefix_len);
    crc = crc32c(crc, zero_csum, sizeof(zero_csum));
    return (uint16_t)(crc & 0xFFFFu);
}

void csum_gd_set(uint32_t fs_seed, uint32_t group, struct ext4_group_desc *gd)
{
    uint16_t crc = csum_gd_compute(fs_seed, group, gd);

    set_le16(&gd->bg_checksum, crc);
}

bool csum_gd_verify(uint32_t fs_seed, uint32_t group, const struct ext4_group_desc *gd)
{
    uint16_t expected = csum_gd_compute(fs_seed, group, gd);
    uint16_t stored = le16(gd->bg_checksum);

    return expected == stored;
}

static uint16_t csum_bitmap_compute(uint32_t fs_seed, const uint8_t *bitmap, size_t len_bytes)
{
    uint32_t crc = crc32c(fs_seed, bitmap, len_bytes);

    return (uint16_t)(crc & 0xFFFFu);
}

void csum_block_bitmap_set(uint32_t fs_seed, const uint8_t *bitmap, size_t len_bytes,
                           struct ext4_group_desc *gd)
{
    uint16_t crc = csum_bitmap_compute(fs_seed, bitmap, len_bytes);

    set_le16(&gd->bg_block_bitmap_csum_lo, crc);
}

bool csum_block_bitmap_verify(uint32_t fs_seed, const uint8_t *bitmap, size_t len_bytes,
                              const struct ext4_group_desc *gd)
{
    uint16_t expected = csum_bitmap_compute(fs_seed, bitmap, len_bytes);
    uint16_t stored = le16(gd->bg_block_bitmap_csum_lo);

    return expected == stored;
}

void csum_inode_bitmap_set(uint32_t fs_seed, const uint8_t *bitmap, size_t len_bytes,
                           struct ext4_group_desc *gd)
{
    uint16_t crc = csum_bitmap_compute(fs_seed, bitmap, len_bytes);

    set_le16(&gd->bg_inode_bitmap_csum_lo, crc);
}

bool csum_inode_bitmap_verify(uint32_t fs_seed, const uint8_t *bitmap, size_t len_bytes,
                              const struct ext4_group_desc *gd)
{
    uint16_t expected = csum_bitmap_compute(fs_seed, bitmap, len_bytes);
    uint16_t stored = le16(gd->bg_inode_bitmap_csum_lo);

    return expected == stored;
}

#define EXT4_GOOD_OLD_INODE_SIZE 128u

static bool inode_has_hi_csum(const struct ext4_inode *inode)
{
    size_t hi_end = offsetof(struct ext4_inode, i_checksum_hi) +
                    sizeof(inode->i_checksum_hi);
    uint16_t extra = le16(inode->i_extra_isize);

    return (EXT4_GOOD_OLD_INODE_SIZE + (size_t)extra) >= hi_end;
}

static uint32_t csum_inode_compute(uint32_t fs_seed, uint32_t ino,
                                   const struct ext4_inode *inode, bool has_hi)
{
    struct ext4_inode tmp;
    uint32_t gen = le32(inode->i_generation);
    uint32_t seed = csum_inode_seed(fs_seed, ino, gen);

    tmp = *inode;
    tmp.i_checksum_lo = 0;
    if (has_hi) {
        tmp.i_checksum_hi = 0;
    }
    return crc32c(seed, &tmp, sizeof(tmp));
}

void csum_inode_set(uint32_t fs_seed, uint32_t ino, struct ext4_inode *inode)
{
    bool has_hi = inode_has_hi_csum(inode);
    uint32_t crc = csum_inode_compute(fs_seed, ino, inode, has_hi);
    uint16_t lo = (uint16_t)(crc & 0xFFFFu);
    uint16_t hi = (uint16_t)((crc >> 16) & 0xFFFFu);

    set_le16(&inode->i_checksum_lo, lo);
    if (has_hi) {
        set_le16(&inode->i_checksum_hi, hi);
    }
}

bool csum_inode_verify(uint32_t fs_seed, uint32_t ino, const struct ext4_inode *inode)
{
    bool has_hi = inode_has_hi_csum(inode);
    uint32_t expected = csum_inode_compute(fs_seed, ino, inode, has_hi);
    uint32_t lo = (uint32_t)le16(inode->i_checksum_lo);
    uint32_t hi = 0;
    uint32_t stored = 0;

    if (!has_hi) {
        return (uint16_t)(expected & 0xFFFFu) == (uint16_t)lo;
    }

    hi = (uint32_t)le16(inode->i_checksum_hi);
    stored = lo | (hi << 16);
    return expected == stored;
}

int csum_dirblk_set(uint32_t inode_seed, uint8_t *blk, size_t block_size)
{
    size_t tail_size = sizeof(struct ext4_dir_entry_tail);
    size_t data_len = 0;
    struct ext4_dir_entry_tail *tail = NULL;
    uint32_t crc = 0;

    if (block_size < tail_size) {
        return -EINVAL;
    }

    data_len = block_size - tail_size;
    tail = (struct ext4_dir_entry_tail *)(blk + data_len);
    tail->det_reserved_zero1 = 0;
    set_le16(&tail->det_rec_len, (uint16_t)tail_size);
    tail->det_reserved_zero2 = 0;
    tail->det_reserved_ft = EXT4_DIR_ENTRY_TAIL_FT;

    crc = crc32c(inode_seed, blk, data_len);
    set_le32(&tail->det_checksum, crc);
    return 0;
}

bool csum_dirblk_verify(uint32_t inode_seed, const uint8_t *blk, size_t block_size)
{
    size_t tail_size = sizeof(struct ext4_dir_entry_tail);
    size_t data_len = 0;
    const struct ext4_dir_entry_tail *tail = NULL;
    uint32_t expected = 0;
    uint32_t stored = 0;

    if (block_size < tail_size) {
        return false;
    }

    data_len = block_size - tail_size;
    tail = (const struct ext4_dir_entry_tail *)(blk + data_len);
    if (le32(tail->det_reserved_zero1) != 0u) {
        return false;
    }
    if (le16(tail->det_rec_len) != tail_size) {
        return false;
    }
    if (tail->det_reserved_zero2 != 0u) {
        return false;
    }
    if (tail->det_reserved_ft != EXT4_DIR_ENTRY_TAIL_FT) {
        return false;
    }

    expected = crc32c(inode_seed, blk, data_len);
    stored = le32(tail->det_checksum);
    return expected == stored;
}

static size_t csum_extblk_tail_offset(const uint8_t *blk, size_t block_size)
{
    const struct ext4_extent_header *eh = NULL;
    uint16_t max_entries = 0;
    size_t tail_off = 0;

    if (block_size < sizeof(struct ext4_extent_header) + 4u) {
        return 0;
    }

    eh = (const struct ext4_extent_header *)blk;
    if (le16(eh->eh_magic) != EXT4_EXTENT_MAGIC) {
        return 0;
    }

    max_entries = le16(eh->eh_max);
    tail_off = sizeof(struct ext4_extent_header) +
               (size_t)max_entries * sizeof(struct ext4_extent);
    if (tail_off + 4u > block_size) {
        return 0;
    }

    return tail_off;
}

int csum_extblk_set(uint32_t inode_seed, uint8_t *blk, size_t block_size)
{
    size_t tail_off = csum_extblk_tail_offset(blk, block_size);
    uint32_t crc = 0;

    if (tail_off == 0) {
        return -EINVAL;
    }

    crc = crc32c(inode_seed, blk, tail_off);
    set_le32(blk + tail_off, crc);
    return 0;
}

bool csum_extblk_verify(uint32_t inode_seed, const uint8_t *blk, size_t block_size)
{
    size_t tail_off = csum_extblk_tail_offset(blk, block_size);
    uint32_t expected = 0;
    uint32_t stored = 0;

    if (tail_off == 0) {
        return false;
    }

    expected = crc32c(inode_seed, blk, tail_off);
    stored = le32_at(blk + tail_off);
    return expected == stored;
}
