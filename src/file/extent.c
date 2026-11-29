#include "extent.h"
#include "bcache.h"
#include "blockdev.h"
#include "byteorder.h"
#include "csum.h"
#include "fs.h"
#include "inode.h"
#include "log.h"

#include <stdlib.h>

#define EXT4_EXT_MAX_DEPTH 5u
#define EXT4_EXT_UNWRITTEN_LIMIT 32768u

static uint64_t extent_idx_leaf(const struct ext4_extent_idx *idx)
{
    uint64_t lo = (uint64_t)le32(idx->ei_leaf_lo);
    uint64_t hi = (uint64_t)le16(idx->ei_leaf_hi);

    return (hi << 32) | lo;
}

static uint64_t extent_start_block(const struct ext4_extent *ext)
{
    uint64_t lo = (uint64_t)le32(ext->ee_start_lo);
    uint64_t hi = (uint64_t)le16(ext->ee_start_hi);

    return (hi << 32) | lo;
}

static int ext_search_leaf(const struct ext4_extent_header *eh, uint32_t lblk,
                           uint64_t *pblk, uint32_t *len)
{
    const uint8_t *base = (const uint8_t *)eh;
    const struct ext4_extent *entries =
        (const struct ext4_extent *)(base + sizeof(struct ext4_extent_header));
    uint16_t count = le16(eh->eh_entries);
    const struct ext4_extent *found = NULL;
    uint16_t i = 0;

    for (i = 0u; i < count; i++) {
        uint32_t start = le32(entries[i].ee_block);

        if (start <= lblk) {
            found = &entries[i];
        } else {
            break;
        }
    }

    if (found == NULL) {
        *pblk = 0u;
        *len = 1u;
        return 0;
    }

    {
        uint32_t ee_block = le32(found->ee_block);
        uint16_t raw_len = le16(found->ee_len);
        bool unwritten = raw_len > EXT4_EXT_UNWRITTEN_LIMIT;
        uint32_t ee_len = unwritten ? (uint32_t)(raw_len - EXT4_EXT_UNWRITTEN_LIMIT)
                                    : (uint32_t)raw_len;
        uint32_t offset = lblk - ee_block;

        if (ee_len == 0u) {
            LOG_ERR("extent: zero-length extent at ee_block=%u", ee_block);
            return -EIO;
        }

        if (offset >= ee_len) {
            *pblk = 0u;
            *len = 1u;
            return 0;
        }

        if (unwritten) {
            *pblk = 0u;
            *len = ee_len - offset;
            return 0;
        }

        *pblk = extent_start_block(found) + (uint64_t)offset;
        *len = ee_len - offset;
        return 0;
    }
}

static uint64_t ext_find_child(const struct ext4_extent_header *eh, uint32_t lblk)
{
    const uint8_t *base = (const uint8_t *)eh;
    const struct ext4_extent_idx *idxs =
        (const struct ext4_extent_idx *)(base + sizeof(struct ext4_extent_header));
    uint16_t count = le16(eh->eh_entries);
    const struct ext4_extent_idx *found = NULL;
    uint16_t i = 0;

    for (i = 0u; i < count; i++) {
        uint32_t ei_block = le32(idxs[i].ei_block);

        if (ei_block <= lblk) {
            found = &idxs[i];
        } else {
            break;
        }
    }

    if (found == NULL) {
        return 0u;
    }

    return extent_idx_leaf(found);
}

static int ext_walk(struct fs *fs, uint32_t inode_seed, const uint8_t *node,
                    uint32_t max_cap, uint32_t expected_depth, uint32_t lblk,
                    uint64_t *pblk, uint32_t *len)
{
    const struct ext4_extent_header *eh = (const struct ext4_extent_header *)node;
    uint16_t magic = le16(eh->eh_magic);
    uint16_t entries = le16(eh->eh_entries);
    uint16_t max_entries = le16(eh->eh_max);
    uint16_t depth = le16(eh->eh_depth);
    uint64_t child_blk = 0;
    uint8_t *child_buf = NULL;
    uint32_t child_cap = 0;
    int rc = 0;

    if (magic != EXT4_EXTENT_MAGIC || max_entries > max_cap ||
        entries > max_entries || depth > EXT4_EXT_MAX_DEPTH) {
        LOG_ERR("extent: corrupt header magic=0x%04x entries=%u max=%u cap=%u depth=%u",
                magic, entries, max_entries, max_cap, depth);
        return -EIO;
    }

    if (expected_depth != UINT32_MAX && depth != expected_depth) {
        LOG_ERR("extent: unexpected depth %u (expected %u)", depth, expected_depth);
        return -EIO;
    }

    if (depth == 0u) {
        return ext_search_leaf(eh, lblk, pblk, len);
    }

    child_blk = ext_find_child(eh, lblk);
    if (child_blk == 0u) {
        *pblk = 0u;
        *len = 1u;
        return 0;
    }

    child_buf = malloc(fs->block_size);
    if (child_buf == NULL) {
        return -ENOMEM;
    }

    rc = bc_read(fs, child_blk, child_buf);
    if (rc < 0) {
        LOG_ERR("extent: read block %llu failed: %d", (unsigned long long)child_blk, rc);
        free(child_buf);
        return rc;
    }

    if (fs->has_csum && !csum_extblk_verify(inode_seed, child_buf, fs->block_size)) {
        LOG_ERR("extent: checksum mismatch at block %llu", (unsigned long long)child_blk);
        free(child_buf);
        return -EIO;
    }

    child_cap = (fs->block_size - (uint32_t)sizeof(struct ext4_extent_header) - 4u) /
                (uint32_t)sizeof(struct ext4_extent);
    rc = ext_walk(fs, inode_seed, child_buf, child_cap,
                  (uint32_t)(depth - 1u), lblk, pblk, len);
    free(child_buf);
    return rc;
}

int ext_map(struct fs *fs, uint32_t ino, const struct ext4_inode *inode,
            uint32_t lblk, uint64_t *pblk, uint32_t *len)
{
    uint32_t gen = 0;
    uint32_t inode_seed = 0;
    uint32_t root_cap = 0;
    const uint8_t *root = NULL;

    if (!inode_uses_extents(inode)) {
        LOG_ERR("extent: inode %u does not use extents", ino);
        return -EINVAL;
    }

    gen = le32(inode->i_generation);
    if (fs->has_csum) {
        inode_seed = csum_inode_seed(fs->fs_seed, ino, gen);
    }

    root = (const uint8_t *)inode->i_block;
    root_cap = (uint32_t)((sizeof(inode->i_block) - sizeof(struct ext4_extent_header)) /
                          sizeof(struct ext4_extent));
    return ext_walk(fs, inode_seed, root, root_cap, UINT32_MAX, lblk, pblk, len);
}
