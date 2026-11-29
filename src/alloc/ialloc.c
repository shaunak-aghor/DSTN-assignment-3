#include "alloc.h"
#include "bitmap.h"
#include "blockdev.h"
#include "byteorder.h"
#include "ext4_disk.h"
#include "fs.h"
#include "inode.h"
#include "log.h"
#include "super.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Group that holds inode ino. */
static uint32_t inode_group(const struct fs *fs, uint32_t ino)
{
    uint32_t inodes_per_group = le32(fs->sb.s_inodes_per_group);

    return (ino - 1u) / inodes_per_group;
}

/*
 * Choose the first group to try for a directory (simplified Orlov allocator, 1.2):
 * a group with at least the average number of free inodes and the fewest
 * directories. Returns the parent's group if no group qualifies.
 */
static uint32_t choose_dir_group(const struct fs *fs, uint32_t parent_group)
{
    uint32_t total_free = le32(fs->sb.s_free_inodes_count);
    uint32_t average = total_free / fs->n_groups;
    uint32_t best = parent_group;
    uint32_t best_dirs = UINT32_MAX;
    uint32_t g = 0;

    for (g = 0; g < fs->n_groups; g++) {
        uint32_t free_inodes = le16(fs->gd[g].bg_free_inodes_count_lo);
        uint32_t dirs = le16(fs->gd[g].bg_used_dirs_count_lo);

        if (free_inodes == 0u || free_inodes < average) {
            continue;
        }
        if (dirs < best_dirs) {
            best = g;
            best_dirs = dirs;
        }
    }
    return best;
}

/* Add delta (+1 or -1) to a 16-bit little-endian counter. */
static void add_le16(uint16_t *field, int delta)
{
    int value = (int)le16(*field);

    value = value + delta;
    set_le16(field, (uint16_t)value);
}

/* Add delta (+1 or -1) to the superblock count of free inodes. */
static void add_sb_free_inodes(struct fs *fs, int delta)
{
    int64_t value = (int64_t)le32(fs->sb.s_free_inodes_count);

    value = value + delta;
    set_le32(&fs->sb.s_free_inodes_count, (uint32_t)value);
}

/* Try to take a free inode in group g. Returns 0 and the bit, or -ENOSPC. */
static int take_inode_in_group(struct fs *fs, uint32_t g, bool is_dir, uint32_t *bit_out)
{
    struct ext4_group_desc *gd = &fs->gd[g];
    struct ext4_group_desc saved_gd;
    uint32_t inodes_per_group = le32(fs->sb.s_inodes_per_group);
    uint32_t unused = le16(gd->bg_itable_unused_lo);
    uint32_t first_unused = inodes_per_group - unused;
    uint8_t *bitmap = NULL;
    uint32_t bit = 0;
    int rc = 0;

    /* Step 2: only a group whose descriptor says it has a free inode. */
    if (le16(gd->bg_free_inodes_count_lo) == 0u) {
        return -ENOSPC;
    }

    bitmap = malloc(fs->block_size);
    if (bitmap == NULL) {
        return -ENOMEM;
    }
    rc = bmp_load_inode(fs, g, bitmap);
    if (rc < 0) {
        free(bitmap);
        return rc;
    }
    rc = bmp_find_zero(bitmap, 0, inodes_per_group, &bit);
    if (rc < 0) {
        LOG_ERR("ialloc: group %u has a free count but no free bit", g);
        free(bitmap);
        return -EIO;
    }

    /* Step 3 and 4: set the bit and update the descriptor counts. */
    saved_gd = *gd;
    bmp_set(bitmap, bit);
    add_le16(&gd->bg_free_inodes_count_lo, -1);
    if (is_dir) {
        add_le16(&gd->bg_used_dirs_count_lo, 1);
    }
    /* bg_itable_unused counts the never-used inodes at the end of the table. */
    if (bit >= first_unused) {
        set_le16(&gd->bg_itable_unused_lo, (uint16_t)(inodes_per_group - bit - 1u));
    }

    rc = bmp_store_inode(fs, g, bitmap);
    free(bitmap);
    if (rc < 0) {
        /* Leave the in-memory counts as they were (AGENTS.md, section 5). */
        *gd = saved_gd;
        return rc;
    }

    *bit_out = bit;
    return 0;
}

int ialloc(struct fs *fs, uint32_t parent, bool is_dir, uint32_t *ino)
{
    struct ext4_inode zero;
    struct ext4_super_block saved_sb;
    uint32_t inodes_per_group = le32(fs->sb.s_inodes_per_group);
    uint32_t parent_group = inode_group(fs, parent);
    uint32_t first_group = parent_group;
    uint32_t tries = 0;
    uint32_t bit = 0;
    uint32_t new_ino = 0;
    int rc = 0;

    if (fs->readonly) {
        return -EROFS;
    }

    /* Step 1: choose the order of groups. */
    if (is_dir) {
        first_group = choose_dir_group(fs, parent_group);
    }

    for (tries = 0; tries < fs->n_groups; tries++) {
        uint32_t g = (first_group + tries) % fs->n_groups;
        struct ext4_group_desc saved_gd = fs->gd[g];

        rc = take_inode_in_group(fs, g, is_dir, &bit);
        if (rc == -ENOSPC) {
            continue;
        }
        if (rc < 0) {
            return rc;
        }

        /* Step 4 (superblock) and step 5: the number and a zeroed inode. */
        saved_sb = fs->sb;
        add_sb_free_inodes(fs, -1);
        rc = sb_write(fs);
        if (rc < 0) {
            fs->gd[g] = saved_gd;
            fs->sb = saved_sb;
            return rc;
        }

        new_ino = g * inodes_per_group + bit + 1u;
        memset(&zero, 0, sizeof(zero));
        rc = inode_write(fs, new_ino, &zero);
        if (rc < 0) {
            return rc;
        }

        LOG_DEBUG("ialloc: inode %u in group %u (dir=%d)", new_ino, g, is_dir);
        *ino = new_ino;
        return 0;
    }

    /* Step 6: no group has a free inode. */
    return -ENOSPC;
}

int ifree(struct fs *fs, uint32_t ino, bool is_dir)
{
    struct ext4_inode inode;
    struct ext4_group_desc saved_gd;
    struct ext4_super_block saved_sb;
    uint32_t inodes_per_group = le32(fs->sb.s_inodes_per_group);
    uint32_t g = 0;
    uint32_t bit = 0;
    uint8_t *bitmap = NULL;
    int rc = 0;

    if (fs->readonly) {
        return -EROFS;
    }
    if (ino < le32(fs->sb.s_first_ino) || ino > le32(fs->sb.s_inodes_count)) {
        LOG_ERR("ifree: inode %u cannot be freed", ino);
        return -EINVAL;
    }

    g = inode_group(fs, ino);
    bit = (ino - 1u) % inodes_per_group;

    bitmap = malloc(fs->block_size);
    if (bitmap == NULL) {
        return -ENOMEM;
    }
    rc = bmp_load_inode(fs, g, bitmap);
    if (rc < 0) {
        free(bitmap);
        return rc;
    }
    if (!bmp_test(bitmap, bit)) {
        LOG_ERR("ifree: inode %u is already free", ino);
        free(bitmap);
        return -EINVAL;
    }

    /* The reverse of ialloc: clear the bit and increase the counts (1.2). */
    saved_gd = fs->gd[g];
    bmp_clear(bitmap, bit);
    add_le16(&fs->gd[g].bg_free_inodes_count_lo, 1);
    if (is_dir) {
        add_le16(&fs->gd[g].bg_used_dirs_count_lo, -1);
    }
    rc = bmp_store_inode(fs, g, bitmap);
    free(bitmap);
    if (rc < 0) {
        fs->gd[g] = saved_gd;
        return rc;
    }

    saved_sb = fs->sb;
    add_sb_free_inodes(fs, 1);
    rc = sb_write(fs);
    if (rc < 0) {
        fs->gd[g] = saved_gd;
        fs->sb = saved_sb;
        return rc;
    }

    /* Set i_dtime, the deletion time, as the kernel does. */
    rc = inode_read(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }
    set_le32(&inode.i_dtime, (uint32_t)time(NULL));
    return inode_write(fs, ino, &inode);
}
