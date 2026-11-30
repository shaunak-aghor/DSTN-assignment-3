#include "super.h"
#include "bcache.h"
#include "blockdev.h"
#include "byteorder.h"
#include "csum.h"
#include "fs.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>

/*
 * A descriptor must point inside the file system: both bitmaps and the whole inode
 * table. Otherwise later block numbers computed from it could wrap around and hit
 * the superblock. Returns true if the locations are possible.
 */
static bool gd_locations_ok(const struct fs *fs, const struct ext4_group_desc *gd)
{
    uint64_t total = sb_blocks_count(&fs->sb);
    uint64_t block_bitmap = le32(gd->bg_block_bitmap_lo);
    uint64_t inode_bitmap = le32(gd->bg_inode_bitmap_lo);
    uint64_t itable = le32(gd->bg_inode_table_lo);
    uint64_t itable_bytes = (uint64_t)le32(fs->sb.s_inodes_per_group) * fs->inode_size;
    uint64_t itable_blocks = itable_bytes / fs->block_size;

    /* A partly used last block still belongs to the table: round up. */
    if (itable_bytes % fs->block_size != 0u) {
        itable_blocks = itable_blocks + 1u;
    }

    if (block_bitmap == 0u || block_bitmap >= total) {
        return false;
    }
    if (inode_bitmap == 0u || inode_bitmap >= total) {
        return false;
    }
    if (itable == 0u || itable + itable_blocks > total) {
        return false;
    }
    return true;
}

static int gdt_load_at(struct fs *fs, uint32_t gdt_block)
{
    uint64_t gdt_off = (uint64_t)gdt_block * (uint64_t)fs->block_size;
    size_t gdt_bytes = (size_t)fs->n_groups * sizeof(struct ext4_group_desc);
    struct ext4_group_desc *gd = NULL;
    uint32_t g = 0;
    int rc = 0;

    gd = calloc(fs->n_groups, sizeof(struct ext4_group_desc));
    if (gd == NULL) {
        return -ENOMEM;
    }

    rc = bdev_read_bytes(&fs->dev, gdt_off, gdt_bytes, gd);
    if (rc < 0) {
        LOG_ERR("gdt: read at block %u failed: %d", gdt_block, rc);
        free(gd);
        return rc;
    }

    for (g = 0u; g < fs->n_groups; g++) {
        if (fs->has_csum && !csum_gd_verify(fs->fs_seed, g, &gd[g])) {
            LOG_ERR("gdt: checksum mismatch in group %u", g);
            free(gd);
            return -EIO;
        }
        if (!gd_locations_ok(fs, &gd[g])) {
            LOG_ERR("gdt: group %u points outside the file system", g);
            free(gd);
            return -EIO;
        }
    }

    free(fs->gd);
    fs->gd = gd;
    return 0;
}

int gdt_load(struct fs *fs)
{
    uint32_t first_data = le32(fs->sb.s_first_data_block);

    return gdt_load_at(fs, first_data + 1u);
}

int gdt_load_backup(struct fs *fs, uint32_t backup_group)
{
    uint64_t gdt_block = 0;

    if (backup_group >= fs->n_groups) {
        return -EINVAL;
    }

    gdt_block = (uint64_t)group_first_block(fs, backup_group) + 1u;
    if (gdt_block > UINT32_MAX) {
        return -EINVAL;
    }

    return gdt_load_at(fs, (uint32_t)gdt_block);
}

void gdt_free(struct fs *fs)
{
    free(fs->gd);
    fs->gd = NULL;
}

struct ext4_group_desc *gd_get(const struct fs *fs, uint32_t group)
{
    if (fs->gd == NULL || group >= fs->n_groups) {
        return NULL;
    }

    return &fs->gd[group];
}

uint32_t gd_block_bitmap(const struct fs *fs, uint32_t group)
{
    const struct ext4_group_desc *gd = gd_get(fs, group);

    if (gd == NULL) {
        return 0u;
    }

    return le32(gd->bg_block_bitmap_lo);
}

uint32_t gd_inode_bitmap(const struct fs *fs, uint32_t group)
{
    const struct ext4_group_desc *gd = gd_get(fs, group);

    if (gd == NULL) {
        return 0u;
    }

    return le32(gd->bg_inode_bitmap_lo);
}

uint32_t gd_inode_table(const struct fs *fs, uint32_t group)
{
    const struct ext4_group_desc *gd = gd_get(fs, group);

    if (gd == NULL) {
        return 0u;
    }

    return le32(gd->bg_inode_table_lo);
}

uint32_t group_first_block(const struct fs *fs, uint32_t group)
{
    uint32_t first_data = le32(fs->sb.s_first_data_block);
    uint32_t bpg = le32(fs->sb.s_blocks_per_group);

    return first_data + group * bpg;
}

static bool is_power_of(uint32_t n, uint32_t base)
{
    if (n < 1u) {
        return false;
    }

    while (n % base == 0u) {
        n /= base;
    }

    return n == 1u;
}

bool group_has_super(uint32_t group)
{
    if (group == 0u || group == 1u) {
        return true;
    }

    if (is_power_of(group, 3u) || is_power_of(group, 5u) || is_power_of(group, 7u)) {
        return true;
    }

    return false;
}

uint32_t gdt_block_count(const struct fs *fs)
{
    uint32_t bytes = fs->n_groups * (uint32_t)sizeof(struct ext4_group_desc);
    uint32_t blocks = bytes / fs->block_size;

    if (bytes % fs->block_size != 0u) {
        blocks = blocks + 1u;
    }
    return blocks;
}

int gd_write(struct fs *fs, uint32_t group)
{
    uint8_t block[BDEV_BLOCK_SIZE];
    struct ext4_group_desc *gd = gd_get(fs, group);
    uint32_t desc_size = (uint32_t)sizeof(struct ext4_group_desc);
    uint32_t per_block = fs->block_size / desc_size;
    uint32_t first_data = le32(fs->sb.s_first_data_block);
    uint32_t blk_index = group / per_block;
    uint32_t blk = first_data + 1u + blk_index;
    uint32_t first_in_block = blk_index * per_block;
    uint32_t g = 0;
    int rc = 0;

    if (gd == NULL) {
        return -EINVAL;
    }
    if (fs->readonly) {
        return -EROFS;
    }
    if (fs->has_csum) {
        csum_gd_set(fs->fs_seed, group, gd);
    }

    /*
     * Several descriptors share one block. Fill every descriptor of the block from
     * the in-memory table (verified at mount), so nothing unverified is written back;
     * the bytes after the last group are kept as they are on disk.
     */
    rc = bc_read(fs, blk, block);
    if (rc < 0) {
        LOG_ERR("gdt: read of block %u failed: %d", blk, rc);
        return rc;
    }
    for (g = first_in_block; g < first_in_block + per_block && g < fs->n_groups; g++) {
        uint32_t off_in_block = (g - first_in_block) * desc_size;

        memcpy(block + off_in_block, &fs->gd[g], desc_size);
    }
    rc = bc_write(fs, blk, block);
    if (rc < 0) {
        LOG_ERR("gdt: write of block %u failed: %d", blk, rc);
        return rc;
    }
    return 0;
}

int gdt_write_all(struct fs *fs)
{
    uint8_t block[BDEV_BLOCK_SIZE];
    uint32_t desc_size = (uint32_t)sizeof(struct ext4_group_desc);
    uint32_t per_block = fs->block_size / desc_size;
    uint32_t block_count = gdt_block_count(fs);
    uint32_t first_data = le32(fs->sb.s_first_data_block);
    uint32_t g = 0;
    uint32_t block_index = 0;
    int rc = 0;

    if (fs->readonly) {
        return -EROFS;
    }

    if (fs->gd == NULL || per_block == 0u) {
        return -EINVAL;
    }

    if (fs->has_csum) {
        for (g = 0; g < fs->n_groups; g++) {
            csum_gd_set(fs->fs_seed, g, &fs->gd[g]);
        }
    }

    for (block_index = 0; block_index < block_count; block_index++) {
        uint32_t first_group = block_index * per_block;
        uint32_t end_group = first_group + per_block;
        uint32_t blk = first_data + 1u + block_index;

        if (end_group > fs->n_groups) {
            end_group = fs->n_groups;
        }
        rc = bdev_read(&fs->dev, blk, block);
        if (rc < 0) {
            LOG_ERR("gdt: read of primary block %u failed: %d", blk, rc);
            return rc;
        }
        for (g = first_group; g < end_group; g++) {
            size_t offset = (size_t)(g - first_group) * desc_size;

            memcpy(block + offset, &fs->gd[g], desc_size);
        }
        rc = bdev_write(&fs->dev, blk, block);
        if (rc < 0) {
            LOG_ERR("gdt: write of primary block %u failed: %d", blk, rc);
            return rc;
        }
    }

    return 0;
}
