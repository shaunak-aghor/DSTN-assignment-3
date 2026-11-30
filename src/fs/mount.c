#include "fs.h"
#include "blockdev.h"
#include "byteorder.h"
#include "extent.h"
#include "inode.h"
#include "journal.h"
#include "orphan.h"
#include "recovery.h"
#include "log.h"
#include "super.h"

#include <stdlib.h>
#include <string.h>

static int mount_restore_super(struct fs *fs, const char *image_path, bool readonly)
{
    int rc = 0;

    if (readonly) {
        rc = bdev_close(&fs->dev);
        if (rc < 0) {
            return rc;
        }
        rc = bdev_open(&fs->dev, image_path, true);
        if (rc < 0) {
            LOG_ERR("mount: cannot open image for superblock repair: %d", rc);
            return rc;
        }
        fs->readonly = false;
    }

    rc = sb_restore_from_backup(fs);
    if (rc < 0) {
        return rc;
    }

    if (readonly) {
        rc = bdev_close(&fs->dev);
        if (rc < 0) {
            return rc;
        }
        rc = bdev_open(&fs->dev, image_path, false);
        if (rc < 0) {
            LOG_ERR("mount: cannot reopen repaired image read-only: %d", rc);
            return rc;
        }
        fs->readonly = true;
    }

    return 0;
}

/*
 * Build the journal block map (jmap: journal block j -> disk block, the extent map of
 * inode 8; presentation 2.3, "Where the journal is: inode 8").
 * Returns 0 and sets *map_out = NULL for an image without a journal.
 */
static int build_journal_map(struct fs *fs, uint64_t **map_out, uint32_t *count_out)
{
    struct ext4_inode jinode;
    uint32_t compat = le32(fs->sb.s_feature_compat);
    uint32_t jino = le32(fs->sb.s_journal_inum);
    uint64_t *map = NULL;
    uint32_t count = 0;
    uint32_t j = 0;
    int rc = 0;

    *map_out = NULL;
    *count_out = 0;
    if ((compat & EXT4_FEATURE_COMPAT_HAS_JOURNAL) == 0u || jino == 0u) {
        return 0;
    }
    rc = inode_read(fs, jino, &jinode);
    if (rc < 0) {
        return rc;
    }
    count = (uint32_t)(inode_size(&jinode) / fs->block_size);
    if (count < 2u) {
        LOG_ERR("mount: journal inode %u is too small", jino);
        return -EIO;
    }
    map = calloc(count, sizeof(uint64_t));
    if (map == NULL) {
        return -ENOMEM;
    }

    /* One ext_map call per extent: it returns the length of the run it found. */
    while (j < count && rc == 0) {
        uint64_t pblk = 0;
        uint32_t len = 0;
        uint32_t k = 0;

        rc = ext_map(fs, jino, &jinode, j, &pblk, &len);
        if (rc == 0 && pblk == 0u) {
            LOG_ERR("mount: journal block %u is not mapped", j);
            rc = -EIO;
        }
        for (k = 0; rc == 0 && k < len && j < count; k++) {
            map[j] = pblk + k;
            j++;
        }
    }
    if (rc < 0) {
        free(map);
        return rc;
    }
    *map_out = map;
    *count_out = count;
    return 0;
}

/*
 * Step 3 of the mount sequence (2.5): replay the journal if it is not empty, then
 * read the superblock and the group descriptors again (the log may hold newer
 * copies of them), and start using the journal.
 */
static int recover_and_load_journal(struct fs *fs)
{
    uint64_t *map = NULL;
    uint32_t count = 0;
    uint32_t replayed = 0;
    uint32_t incompat = le32(fs->sb.s_feature_incompat);
    bool needs_recovery = (incompat & EXT4_FEATURE_INCOMPAT_RECOVER) != 0u;
    int rc = build_journal_map(fs, &map, &count);

    if (rc < 0 || map == NULL) {
        return rc;
    }
    if (needs_recovery && fs->readonly) {
        LOG_ERR("mount: the journal needs recovery, which needs a writable image");
        free(map);
        return -EROFS;
    }
    if (!fs->readonly) {
        rc = jnl_recover(fs, map, count, &replayed);
    }
    if (rc == 0 && replayed > 0u) {
        rc = sb_load(fs);
        if (rc == 0) {
            rc = gdt_load(fs);
        }
    }
    if (rc == 0) {
        rc = jnl_load(fs, map, count);
    }
    if (rc < 0) {
        free(map);
    }
    return rc;
}

/* Step 4 of the mount sequence; orphan_cleanup uses one transaction per inode. */
static int cleanup_orphans(struct fs *fs)
{
    uint32_t count = 0;
    int rc = 0;

    if (fs->readonly || le32(fs->sb.s_last_orphan) == 0u) {
        return 0;
    }
    rc = orphan_cleanup(fs, &count);
    if (rc < 0) {
        return rc;
    }
    LOG_INFO("mount: %u orphan inodes finished", count);
    return 0;
}

int fs_mount(struct fs *fs, const char *image_path, bool readonly)
{
    uint32_t incompat = 0;
    int rc = 0;

    memset(fs, 0, sizeof(*fs));
    fs->readonly = readonly;

    /* Step 0: open the image file. */
    rc = bdev_open(&fs->dev, image_path, !readonly);
    if (rc < 0) {
        LOG_ERR("mount: cannot open %s: %d", image_path, rc);
        return rc;
    }

    /* Step 1: read and validate the superblock at byte 1024. */
    rc = sb_load(fs);
    if (rc < 0) {
        LOG_WARN("mount: primary superblock invalid (%d); trying a backup", rc);
        rc = mount_restore_super(fs, image_path, readonly);
        if (rc < 0) {
            bdev_close(&fs->dev);
            return rc;
        }
    }

    /* Step 2: load the group descriptors and verify their checksums. */
    rc = gdt_load(fs);
    if (rc < 0) {
        bdev_close(&fs->dev);
        return rc;
    }

    /* Step 3: journal recovery runs before any other access (2.5). */
    rc = recover_and_load_journal(fs);
    if (rc < 0) {
        gdt_free(fs);
        bdev_close(&fs->dev);
        return rc;
    }

    /* Step 4: finish the deletes and truncates on the orphan list (2.5). */
    rc = cleanup_orphans(fs);
    if (rc < 0) {
        jnl_unload(fs);
        gdt_free(fs);
        bdev_close(&fs->dev);
        return rc;
    }

    /* Step 5: set the recover flag while mounted; a clean unmount clears it (2.5). */
    if (fs->jnl.loaded && !fs->readonly) {
        incompat = le32(fs->sb.s_feature_incompat);
        set_le32(&fs->sb.s_feature_incompat, incompat | EXT4_FEATURE_INCOMPAT_RECOVER);
        rc = sb_write(fs);
        if (rc == 0) {
            rc = bdev_flush(&fs->dev);
        }
        if (rc < 0) {
            jnl_unload(fs);
            gdt_free(fs);
            bdev_close(&fs->dev);
            return rc;
        }
    }

    LOG_INFO("mount: %s, %u groups, block size %u%s", image_path, fs->n_groups,
             fs->block_size, fs->readonly ? ", read-only" : "");
    return 0;
}

void fs_unmount(struct fs *fs)
{
    uint32_t incompat = 0;
    bool had_journal = fs->jnl.loaded;
    int rc = 0;

    /* Checkpoint everything, then clear the recover flag: the image is clean. */
    rc = jnl_unload(fs);
    if (rc == 0 && had_journal && !fs->readonly) {
        incompat = le32(fs->sb.s_feature_incompat);
        set_le32(&fs->sb.s_feature_incompat, incompat & ~EXT4_FEATURE_INCOMPAT_RECOVER);
        rc = sb_write(fs);
        if (rc == 0) {
            rc = bdev_flush(&fs->dev);
        }
    }
    if (rc < 0) {
        LOG_ERR("unmount: the image was not closed cleanly: %d", rc);
    }
    free(fs->open_inodes);
    fs->open_inodes = NULL;
    fs->open_count = 0;
    gdt_free(fs);
    bdev_close(&fs->dev);
}
