#include "super.h"
#include "blockdev.h"
#include "byteorder.h"
#include "csum.h"
#include "fs.h"
#include "log.h"

#include <stdlib.h>

int gdt_load(struct fs *fs)
{
    uint32_t first_data = le32(fs->sb.s_first_data_block);
    uint32_t gdt_block = first_data + 1u;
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

    if (fs->has_csum) {
        for (g = 0u; g < fs->n_groups; g++) {
            if (!csum_gd_verify(fs->fs_seed, g, &gd[g])) {
                LOG_ERR("gdt: checksum mismatch in group %u", g);
                free(gd);
                return -EIO;
            }
        }
    }

    free(fs->gd);
    fs->gd = gd;
    return 0;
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
