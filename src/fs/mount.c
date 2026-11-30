#include "fs.h"
#include "blockdev.h"
#include "byteorder.h"
#include "log.h"
#include "super.h"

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

    LOG_INFO("mount: %s, %u groups, block size %u%s", image_path, fs->n_groups,
             fs->block_size, fs->readonly ? ", read-only" : "");
    return 0;
}

void fs_unmount(struct fs *fs)
{
    gdt_free(fs);
    bdev_close(&fs->dev);
}
