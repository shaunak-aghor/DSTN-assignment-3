#include "fs.h"
#include "blockdev.h"
#include "byteorder.h"
#include "extent.h"
#include "inode.h"
#include "journal.h"
#include "log.h"
#include "super.h"

#include <stdlib.h>
#include <string.h>

/*
 * Build the journal block map (jmap: journal block j -> disk block, the extent map of
 * inode 8; presentation 2.3, "Where the journal is: inode 8") and load the journal.
 * Nothing happens for an image without a journal.
 */
static int load_journal(struct fs *fs)
{
    struct ext4_inode jinode;
    uint32_t compat = le32(fs->sb.s_feature_compat);
    uint32_t jino = le32(fs->sb.s_journal_inum);
    uint64_t *map = NULL;
    uint32_t count = 0;
    uint32_t j = 0;
    int rc = 0;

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
    if (rc == 0) {
        rc = jnl_load(fs, map, count);
    }
    if (rc < 0) {
        free(map);
    }
    return rc;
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
        bdev_close(&fs->dev);
        return rc;
    }

    /* Step 2: load the group descriptors and verify their checksums. */
    rc = gdt_load(fs);
    if (rc < 0) {
        bdev_close(&fs->dev);
        return rc;
    }

    /*
     * Step 3: journal recovery must run before any other access (2.5).
     * Replay is not implemented yet (milestone M4), so such an image is refused.
     */
    incompat = le32(fs->sb.s_feature_incompat);
    if ((incompat & EXT4_FEATURE_INCOMPAT_RECOVER) != 0u) {
        LOG_ERR("mount: the journal needs recovery, which is not implemented yet; "
                "run e2fsck first");
        gdt_free(fs);
        bdev_close(&fs->dev);
        return -EIO;
    }

    /* Load the journal (inode 8), so every later change goes through it (2.3). */
    rc = load_journal(fs);
    if (rc < 0) {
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
    gdt_free(fs);
    bdev_close(&fs->dev);
}
