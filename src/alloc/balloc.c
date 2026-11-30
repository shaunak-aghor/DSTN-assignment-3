#include "alloc.h"
#include "bitmap.h"
#include "byteorder.h"
#include "ext4_disk.h"
#include "fs.h"
#include "journal.h"
#include "log.h"
#include "super.h"

#include <stdlib.h>

/* A run of free blocks inside one group: bitmap position and length. */
struct run {
    uint32_t group;
    uint32_t bit;
    uint32_t len;
};

/*
 * Scan bits from..count-1 of a block bitmap for a run of want free bits.
 * Returns true and the run in *found when a full-length run exists.
 * Otherwise returns false; *longest is updated if a longer partial run was seen.
 */
static bool find_run(const struct fs *fs, const uint8_t *bitmap, uint32_t group, uint32_t from,
                     uint32_t count, uint32_t want, struct run *found, struct run *longest)
{
    uint64_t group_start = group_first_block(fs, group);
    uint32_t bit = 0;
    uint32_t run_start = from;
    uint32_t run_len = 0;

    for (bit = from; bit < count; bit++) {
        /* A block freed since the last checkpoint is not reused yet (quarantine, 2.3). */
        if (bmp_test(bitmap, bit) || jnl_is_quarantined(fs, group_start + bit)) {
            run_len = 0;
            continue;
        }
        if (run_len == 0u) {
            run_start = bit;
        }
        run_len++;

        if (run_len > longest->len) {
            longest->group = group;
            longest->bit = run_start;
            longest->len = run_len;
        }
        if (run_len == want) {
            found->group = group;
            found->bit = run_start;
            found->len = run_len;
            return true;
        }
    }
    return false;
}

/* Subtract (or add, for a negative n) n blocks from the superblock free count. */
static void sb_sub_free_blocks(struct fs *fs, int64_t n)
{
    uint64_t value = sb_free_blocks_count(&fs->sb);

    value = (uint64_t)((int64_t)value - n);
    sb_set_free_blocks_count(&fs->sb, value);
}

/* Mark the run as used in its bitmap and update the counts in all three places (1.2). */
static int take_run(struct fs *fs, const struct run *r, uint8_t *bitmap)
{
    struct ext4_group_desc *gd = &fs->gd[r->group];
    struct ext4_group_desc saved_gd;
    struct ext4_super_block saved_sb;
    uint32_t free_in_group = le16(gd->bg_free_blocks_count_lo);
    uint32_t i = 0;
    int rc = 0;

    rc = bmp_load_block(fs, r->group, bitmap);
    if (rc < 0) {
        return rc;
    }
    for (i = 0; i < r->len; i++) {
        bmp_set(bitmap, r->bit + i);
    }

    /* Keep the old descriptor and superblock, so a failed write leaves them as they were. */
    saved_gd = *gd;
    saved_sb = fs->sb;
    set_le16(&gd->bg_free_blocks_count_lo, (uint16_t)(free_in_group - r->len));
    rc = bmp_store_block(fs, r->group, bitmap);
    if (rc < 0) {
        *gd = saved_gd;
        return rc;
    }

    sb_sub_free_blocks(fs, (int64_t)r->len);
    rc = sb_write(fs);
    if (rc < 0) {
        *gd = saved_gd;
        fs->sb = saved_sb;
    }
    return rc;
}

/* One search of the bitmaps (steps 1 to 3 of balloc). */
static int balloc_once(struct fs *fs, uint64_t goal, uint32_t want, uint64_t *start,
                       uint32_t *got)
{
    uint32_t first_data = le32(fs->sb.s_first_data_block);
    uint32_t blocks_per_group = le32(fs->sb.s_blocks_per_group);
    uint64_t total = sb_blocks_count(&fs->sb);
    uint32_t goal_group = 0;
    uint32_t goal_bit = 0;
    uint32_t tries = 0;
    struct run found = {0, 0, 0};
    struct run longest = {0, 0, 0};
    bool have_full = false;
    uint8_t *bitmap = NULL;
    int rc = 0;

    if (fs->readonly) {
        return -EROFS;
    }
    if (want == 0u) {
        return -EINVAL;
    }

    /* The goal is only a hint; an invalid goal means "start at the first group". */
    if (goal < first_data || goal >= total) {
        goal = first_data;
    }
    goal_group = (uint32_t)((goal - first_data) / blocks_per_group);
    goal_bit = (uint32_t)(goal - group_first_block(fs, goal_group));

    bitmap = malloc(fs->block_size);
    if (bitmap == NULL) {
        return -ENOMEM;
    }

    /*
     * Steps 1 and 2: the goal group from the goal onwards (a run at exactly the goal is
     * found first), then the following groups, then the start of the goal group.
     */
    for (tries = 0; tries <= fs->n_groups && !have_full; tries++) {
        uint32_t g = (goal_group + tries) % fs->n_groups;
        uint32_t from = 0;
        uint32_t count = group_block_count(fs, g);

        if (tries == 0u) {
            from = goal_bit;
        }
        if (le16(fs->gd[g].bg_free_blocks_count_lo) == 0u) {
            continue;
        }

        rc = bmp_load_block(fs, g, bitmap);
        if (rc < 0) {
            free(bitmap);
            return rc;
        }
        have_full = find_run(fs, bitmap, g, from, count, want, &found, &longest);
    }

    /* Step 3: no full-length run; take the longest run seen. */
    if (!have_full) {
        if (longest.len == 0u) {
            free(bitmap);
            return -ENOSPC;
        }
        found = longest;
    }

    rc = take_run(fs, &found, bitmap);
    free(bitmap);
    if (rc < 0) {
        return rc;
    }

    *start = (uint64_t)group_first_block(fs, found.group) + found.bit;
    *got = found.len;
    LOG_DEBUG("balloc: goal %llu want %u -> %llu + %u", (unsigned long long)goal, want,
              (unsigned long long)*start, *got);
    return 0;
}

int balloc(struct fs *fs, uint64_t goal, uint32_t want, uint64_t *start, uint32_t *got)
{
    int rc = balloc_once(fs, goal, want, start, got);

    /*
     * Blocks freed by committed transactions wait in quarantine until a checkpoint
     * (2.3), so a full disk may only look full: checkpoint once and search again.
     */
    if (rc == -ENOSPC && jnl_has_committed_quarantine(fs)) {
        LOG_INFO("balloc: no free block outside the quarantine; checkpointing");
        rc = jnl_checkpoint(fs);
        if (rc < 0) {
            return rc;
        }
        rc = balloc_once(fs, goal, want, start, got);
    }
    return rc;
}

/* Free the blocks [bit, bit + len) of group g. */
static int free_in_group(struct fs *fs, uint32_t g, uint32_t bit, uint32_t len,
                         uint8_t *bitmap)
{
    struct ext4_group_desc *gd = &fs->gd[g];
    struct ext4_group_desc saved_gd;
    struct ext4_super_block saved_sb;
    uint32_t free_in_group = le16(gd->bg_free_blocks_count_lo);
    uint32_t i = 0;
    int rc = 0;

    rc = bmp_load_block(fs, g, bitmap);
    if (rc < 0) {
        return rc;
    }
    for (i = 0; i < len; i++) {
        if (!bmp_test(bitmap, bit + i)) {
            LOG_ERR("bfree: block %u of group %u is already free", bit + i, g);
            return -EINVAL;
        }
    }
    for (i = 0; i < len; i++) {
        bmp_clear(bitmap, bit + i);
    }

    saved_gd = *gd;
    saved_sb = fs->sb;
    set_le16(&gd->bg_free_blocks_count_lo, (uint16_t)(free_in_group + len));
    rc = bmp_store_block(fs, g, bitmap);
    if (rc < 0) {
        *gd = saved_gd;
        return rc;
    }

    sb_sub_free_blocks(fs, -(int64_t)len);
    rc = sb_write(fs);
    if (rc < 0) {
        *gd = saved_gd;
        fs->sb = saved_sb;
        return rc;
    }

    /* An old log copy of these blocks may still exist until the checkpoint. */
    return jnl_quarantine_add(fs, group_first_block(fs, g) + bit, len);
}

int bfree(struct fs *fs, uint64_t start, uint32_t len)
{
    uint32_t first_data = le32(fs->sb.s_first_data_block);
    uint32_t blocks_per_group = le32(fs->sb.s_blocks_per_group);
    uint64_t total = sb_blocks_count(&fs->sb);
    uint64_t blk = start;
    uint64_t end = start + len;
    uint8_t *bitmap = NULL;
    int rc = 0;

    if (fs->readonly) {
        return -EROFS;
    }
    if (start < first_data || end > total || len == 0u) {
        return -EINVAL;
    }

    bitmap = malloc(fs->block_size);
    if (bitmap == NULL) {
        return -ENOMEM;
    }

    /* Free group by group; a range of an extent may end in the next group. */
    while (blk < end) {
        uint32_t g = (uint32_t)((blk - first_data) / blocks_per_group);
        uint32_t bit = (uint32_t)(blk - group_first_block(fs, g));
        uint32_t room = group_block_count(fs, g) - bit;
        uint32_t n = room;

        if ((uint64_t)n > end - blk) {
            n = (uint32_t)(end - blk);
        }
        rc = free_in_group(fs, g, bit, n, bitmap);
        if (rc < 0) {
            free(bitmap);
            return rc;
        }
        blk = blk + n;
    }

    free(bitmap);
    return 0;
}
