/*
 * Checkpoint and quarantine (presentation 2.4, and 2.3 "A hazard: replaying an
 * old copy over a reused block").
 */
#include "journal.h"
#include "blockdev.h"
#include "byteorder.h"
#include "crc32c.h"
#include "fs.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>

/*
 * Empty the quarantine except for the ranges freed by a transaction that is still
 * open (a checkpoint for space during jnl_commit, or for balloc): that transaction's
 * copies are not home yet, so its freed blocks must still not be reused.
 */
static void keep_open_tx_quarantine(struct journal *j)
{
    uint32_t keep = 0;
    uint32_t i = 0;

    if (j->in_tx) {
        keep = j->quarantine_count - j->tx_quarantine_start;
        for (i = 0; i < keep; i++) {
            j->quarantine[i] = j->quarantine[j->tx_quarantine_start + i];
        }
    }
    j->quarantine_count = keep;
    j->tx_quarantine_start = 0;
}

int jnl_checkpoint(struct fs *fs)
{
    struct journal *j = &fs->jnl;
    uint8_t *block = NULL;
    uint32_t i = 0;
    uint32_t crc = 0;
    int rc = 0;

    if (!j->loaded || fs->readonly) {
        return 0;
    }
    if (j->failed) {
        return -EIO;
    }

    /* 1. Every committed block to its home location, then flush. */
    for (i = 0; i < j->checkpoint.count && rc == 0; i++) {
        rc = bdev_write(&fs->dev, j->checkpoint.items[i].blk, j->checkpoint.items[i].data);
        if (i == 0u) {
            /* Crash case D: some home blocks are new, some old; the log is intact. */
            bdev_flush(&fs->dev);
            jnl_crash_point(fs, "checkpoint_home");
        }
    }
    if (rc == 0) {
        rc = bdev_flush(&fs->dev);
    }
    jnl_crash_point(fs, "checkpoint_jsb");
    if (rc < 0) {
        LOG_ERR("journal: checkpoint home writes failed: %d", rc);
        return rc;
    }

    /* 2. The log is empty: s_start = 0, s_sequence = next transaction; then flush. */
    set_be32(&j->jsb.s_start, 0u);
    set_be32(&j->jsb.s_sequence, j->next_tid);
    j->jsb.s_checksum = 0;
    crc = crc32c(~0u, &j->jsb, sizeof(j->jsb));
    set_be32(&j->jsb.s_checksum, crc);

    block = malloc(fs->block_size);
    if (block == NULL) {
        return -ENOMEM;
    }
    rc = bdev_read(&fs->dev, j->map[0], block);
    if (rc == 0) {
        memcpy(block, &j->jsb, sizeof(j->jsb));
        rc = bdev_write(&fs->dev, j->map[0], block);
    }
    free(block);
    if (rc == 0) {
        rc = bdev_flush(&fs->dev);
    }
    if (rc < 0) {
        LOG_ERR("journal: writing the journal superblock failed: %d", rc);
        return rc;
    }

    /* 3. Nothing is waiting any more: no copies, no quarantine, head at s_first. */
    LOG_INFO("journal: checkpoint wrote %u blocks home", j->checkpoint.count);
    bc_list_clear(&j->checkpoint);
    keep_open_tx_quarantine(j);
    j->head = j->first;
    jnl_crash_point(fs, "after_checkpoint");
    return 0;
}

int jnl_quarantine_add(struct fs *fs, uint64_t start, uint32_t len)
{
    struct journal *j = &fs->jnl;
    struct quarantine_range *ranges = NULL;
    uint32_t new_capacity = 0;

    if (!j->loaded) {
        return 0;
    }
    if (j->quarantine_count == j->quarantine_capacity) {
        new_capacity = j->quarantine_capacity * 2u;
        if (new_capacity == 0u) {
            new_capacity = 16u;
        }
        ranges = realloc(j->quarantine, (size_t)new_capacity * sizeof(*ranges));
        if (ranges == NULL) {
            return -ENOMEM;
        }
        j->quarantine = ranges;
        j->quarantine_capacity = new_capacity;
    }
    j->quarantine[j->quarantine_count].start = start;
    j->quarantine[j->quarantine_count].len = len;
    j->quarantine_count++;
    return 0;
}

bool jnl_is_quarantined(const struct fs *fs, uint64_t blk)
{
    const struct journal *j = &fs->jnl;
    uint32_t i = 0;

    for (i = 0; i < j->quarantine_count; i++) {
        uint64_t start = j->quarantine[i].start;
        uint64_t end = start + j->quarantine[i].len;

        if (blk >= start && blk < end) {
            return true;
        }
    }
    return false;
}

bool jnl_has_committed_quarantine(const struct fs *fs)
{
    const struct journal *j = &fs->jnl;
    uint32_t committed = j->quarantine_count;

    if (j->in_tx) {
        committed = j->tx_quarantine_start;
    }
    return committed > 0u;
}
