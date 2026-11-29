/*
 * JBD2 journal: load, transactions and commit (presentation 2.3).
 *
 * The log is written in the CSUM_V3 format of JBD2: 16-byte tags
 * (journal_block_tag3_t), a CRC32C tail in every descriptor block, and a CRC32C
 * in the commit block and the journal superblock. All JBD2 fields are big-endian.
 */
#include "journal.h"
#include "blockdev.h"
#include "byteorder.h"
#include "crc32c.h"
#include "fs.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define JSB_SIZE 1024u
#define TAG_SIZE 16u
#define UUID_SIZE 16u
#define HEADER_SIZE 12u
#define TAIL_SIZE 4u

/* ------------------------------------------------------------ journal superblock */

static void jsb_set_checksum(journal_superblock_t *jsb)
{
    uint32_t crc = 0;

    jsb->s_checksum = 0;
    crc = crc32c(~0u, jsb, sizeof(*jsb));
    set_be32(&jsb->s_checksum, crc);
}

bool jnl_jsb_checksum_ok(const journal_superblock_t *jsb)
{
    journal_superblock_t copy = *jsb;
    uint32_t stored = be32(jsb->s_checksum);
    uint32_t crc = 0;

    copy.s_checksum = 0;
    crc = crc32c(~0u, &copy, sizeof(copy));
    return crc == stored;
}

/* Write the in-memory journal superblock to journal block 0 and flush. */
static int jsb_write(struct fs *fs)
{
    uint8_t *block = NULL;
    int rc = 0;

    jsb_set_checksum(&fs->jnl.jsb);
    block = malloc(fs->block_size);
    if (block == NULL) {
        return -ENOMEM;
    }
    rc = bdev_read(&fs->dev, fs->jnl.map[0], block);
    if (rc == 0) {
        memcpy(block, &fs->jnl.jsb, JSB_SIZE);
        rc = bdev_write(&fs->dev, fs->jnl.map[0], block);
    }
    free(block);
    if (rc == 0) {
        rc = bdev_flush(&fs->dev);
    }
    return rc;
}

/* Check the journal superblock that jnl_load read. */
static int jsb_validate(const struct fs *fs, const journal_superblock_t *jsb, uint32_t count)
{
    uint32_t maxlen = be32(jsb->s_maxlen);
    uint32_t first = be32(jsb->s_first);
    uint32_t incompat = be32(jsb->s_feature_incompat);

    if (be32(jsb->s_header.h_magic) != JBD2_MAGIC_NUMBER ||
        be32(jsb->s_header.h_blocktype) != JBD2_SUPERBLOCK_V2) {
        LOG_ERR("journal: bad superblock magic or type");
        return -EIO;
    }
    if (be32(jsb->s_blocksize) != fs->block_size || maxlen > count || first == 0u ||
        first >= maxlen) {
        LOG_ERR("journal: bad geometry (block size %u, maxlen %u, first %u, %u blocks)",
                be32(jsb->s_blocksize), maxlen, first, count);
        return -EIO;
    }
    if ((incompat & ~JNL_KNOWN_INCOMPAT) != 0u) {
        LOG_ERR("journal: unsupported incompat features 0x%x", incompat);
        return -ENOTSUP;
    }
    if ((incompat & JBD2_FEATURE_INCOMPAT_CSUM_V3) != 0u && !jnl_jsb_checksum_ok(jsb)) {
        LOG_ERR("journal: superblock checksum mismatch");
        return -EIO;
    }
    if (be32(jsb->s_start) != 0u) {
        LOG_ERR("journal: not empty (s_start %u); it must be replayed first",
                be32(jsb->s_start));
        return -EIO;
    }
    return 0;
}

/* Read EXT4FUSE_CRASH_AT and EXT4FUSE_CRASH_COUNT (crash tests, issue #40). */
static void read_crash_settings(struct journal *j)
{
    const char *point = getenv("EXT4FUSE_CRASH_AT");
    const char *count = getenv("EXT4FUSE_CRASH_COUNT");

    j->crash_at[0] = '\0';
    j->crash_count = 1;
    j->crash_hits = 0;
    if (point != NULL) {
        strncpy(j->crash_at, point, sizeof(j->crash_at) - 1u);
        j->crash_at[sizeof(j->crash_at) - 1u] = '\0';
    }
    if (count != NULL && atoi(count) > 0) {
        j->crash_count = (uint32_t)atoi(count);
    }
}

void jnl_crash_point(struct fs *fs, const char *point)
{
    struct journal *j = &fs->jnl;

    if (j->crash_at[0] == '\0' || strcmp(j->crash_at, point) != 0) {
        return;
    }
    j->crash_hits++;
    if (j->crash_hits == j->crash_count) {
        LOG_ERR("crash test: exiting at '%s' (hit %u)", point, j->crash_hits);
        _exit(1);
    }
}

int jnl_load(struct fs *fs, uint64_t *map, uint32_t count)
{
    struct journal *j = &fs->jnl;
    uint8_t *block = NULL;
    uint32_t incompat = 0;
    uint32_t compat = 0;
    const char *eager = getenv("EXT4FUSE_EAGER_CHECKPOINT");
    int rc = 0;

    block = malloc(fs->block_size);
    if (block == NULL) {
        return -ENOMEM;
    }
    rc = bdev_read(&fs->dev, map[0], block);
    if (rc == 0) {
        memcpy(&j->jsb, block, JSB_SIZE);
        rc = jsb_validate(fs, &j->jsb, count);
    }
    free(block);
    if (rc < 0) {
        return rc;
    }

    j->map = map;
    j->maxlen = be32(j->jsb.s_maxlen);
    j->first = be32(j->jsb.s_first);
    j->head = j->first;
    j->next_tid = be32(j->jsb.s_sequence);
    j->csum_seed = crc32c(~0u, j->jsb.s_uuid, UUID_SIZE);
    j->eager_checkpoint = eager != NULL && eager[0] == '1';
    j->failed = false;
    j->tx_quarantine_start = 0;
    read_crash_settings(j);
    j->loaded = true;

    /* Our log uses the CSUM_V3 format (presentation 2.3, "Descriptor block and tags"). */
    incompat = be32(j->jsb.s_feature_incompat);
    if ((incompat & JBD2_FEATURE_INCOMPAT_CSUM_V3) == 0u && !fs->readonly) {
        /* Only one checksum version may be set, or e2fsck refuses the journal. */
        incompat = incompat & ~JBD2_FEATURE_INCOMPAT_CSUM_V2;
        set_be32(&j->jsb.s_feature_incompat, incompat | JBD2_FEATURE_INCOMPAT_CSUM_V3);
        compat = be32(j->jsb.s_feature_compat);
        set_be32(&j->jsb.s_feature_compat, compat & ~JBD2_FEATURE_COMPAT_CHECKSUM);
        j->jsb.s_checksum_type = JBD2_CRC32C_CHKSUM;
        rc = jsb_write(fs);
        if (rc < 0) {
            j->loaded = false;
            return rc;
        }
    }
    LOG_INFO("journal: %u blocks, first %u, next transaction %u", j->maxlen, j->first,
             j->next_tid);
    return 0;
}

int jnl_unload(struct fs *fs)
{
    struct journal *j = &fs->jnl;
    int rc = 0;

    if (!j->loaded) {
        return 0;
    }
    if (j->failed) {
        /* Keep the log as it is: s_start stays, so the log must be replayed first. */
        LOG_ERR("journal: failed earlier; the log is left for recovery");
        rc = -EIO;
    } else if (!fs->readonly) {
        rc = jnl_checkpoint(fs);
    }
    free(j->map);
    j->map = NULL;
    bc_list_clear(&j->tx);
    bc_list_clear(&j->checkpoint);
    free(j->quarantine);
    j->quarantine = NULL;
    j->quarantine_count = 0;
    j->quarantine_capacity = 0;
    j->loaded = false;
    return rc;
}

/* ------------------------------------------------------------ transactions */

int jnl_begin(struct fs *fs)
{
    struct journal *j = &fs->jnl;
    size_t gd_bytes = (size_t)fs->n_groups * sizeof(struct ext4_group_desc);

    if (!j->loaded || fs->readonly) {
        return 0;
    }
    if (j->failed) {
        return -EROFS;
    }
    /* Keep copies, so jnl_abort can undo the in-memory counts of a failed operation. */
    j->saved_gd = malloc(gd_bytes);
    if (j->saved_gd == NULL) {
        return -ENOMEM;
    }
    memcpy(j->saved_gd, fs->gd, gd_bytes);
    j->saved_sb = fs->sb;
    j->tx_quarantine_start = j->quarantine_count;
    j->in_tx = true;
    return 0;
}

/*
 * A write to the log failed, so its state on disk is unknown (JBD2's journal abort).
 * No more transactions: jnl_begin returns -EROFS, and the log is never marked empty,
 * so the committed transactions survive: the next mount sees s_start != 0 and must
 * replay the log first (jnl_recover, issue #38; until then the mount refuses it).
 */
static void jnl_fail(struct fs *fs, uint32_t tid, int rc)
{
    LOG_ERR("journal: commit of transaction %u failed: %d; no more writes until remount",
            tid, rc);
    fs->jnl.failed = true;
}

static void end_transaction(struct journal *j)
{
    bc_list_clear(&j->tx);
    free(j->saved_gd);
    j->saved_gd = NULL;
    j->in_tx = false;
}

void jnl_abort(struct fs *fs)
{
    struct journal *j = &fs->jnl;
    size_t gd_bytes = (size_t)fs->n_groups * sizeof(struct ext4_group_desc);

    if (!j->in_tx) {
        return;
    }
    /* Nothing of the transaction reached the disk; undo the in-memory changes too. */
    fs->sb = j->saved_sb;
    memcpy(fs->gd, j->saved_gd, gd_bytes);
    /* Its frees did not happen, so its quarantine ranges go too. */
    j->quarantine_count = j->tx_quarantine_start;
    LOG_DEBUG("journal: transaction aborted (%u blocks dropped)", j->tx.count);
    end_transaction(j);
}

/* Tags that fit in one descriptor: the first is followed by the 16-byte UUID. */
static uint32_t tags_per_descriptor(const struct fs *fs)
{
    uint32_t space = fs->block_size - HEADER_SIZE - TAIL_SIZE;

    return 1u + (space - TAG_SIZE - UUID_SIZE) / TAG_SIZE;
}

uint32_t jnl_blocks_needed(const struct fs *fs, uint32_t n)
{
    uint32_t per = tags_per_descriptor(fs);
    uint32_t descriptors = (n + per - 1u) / per;

    return n + descriptors + 1u;
}

static void put_header(uint8_t *block, uint32_t type, uint32_t tid)
{
    set_be32(block, JBD2_MAGIC_NUMBER);
    set_be32(block + 4, type);
    set_be32(block + 8, tid);
}

/* CSUM_V3 tag checksum: crc32c(seed, be32 sequence), then over the logged block. */
static uint32_t tag_checksum(const struct fs *fs, uint32_t tid, const uint8_t *logged)
{
    uint8_t seq[4];
    uint32_t crc = 0;

    set_be32(seq, tid);
    crc = crc32c(fs->jnl.csum_seed, seq, sizeof(seq));
    return crc32c(crc, logged, fs->block_size);
}

/*
 * Write one descriptor block at journal block j_desc and the copies of tx entries
 * [from, from + n) right after it. Returns 0 or a negative errno.
 */
static int write_descriptor_and_copies(struct fs *fs, uint32_t tid, uint32_t j_desc,
                                       uint32_t from, uint32_t n)
{
    struct journal *j = &fs->jnl;
    uint8_t *desc = calloc(1, fs->block_size);
    uint8_t *copy = malloc(fs->block_size);
    uint32_t off = HEADER_SIZE;
    uint32_t i = 0;
    int rc = 0;

    if (desc == NULL || copy == NULL) {
        free(desc);
        free(copy);
        return -ENOMEM;
    }
    put_header(desc, JBD2_DESCRIPTOR_BLOCK, tid);

    for (i = 0; i < n && rc == 0; i++) {
        struct bc_entry *e = &j->tx.items[from + i];
        uint32_t flags = 0;

        memcpy(copy, e->data, fs->block_size);
        /* Escape: a copy that starts with the magic would look like a journal block. */
        if (be32_at(copy) == JBD2_MAGIC_NUMBER) {
            set_be32(copy, 0u);
            flags = flags | JBD2_FLAG_ESCAPE;
        }
        if (i > 0u) {
            flags = flags | JBD2_FLAG_SAME_UUID;
        }
        if (i == n - 1u) {
            flags = flags | JBD2_FLAG_LAST_TAG;
        }

        set_be32(desc + off, (uint32_t)(e->blk & 0xFFFFFFFFu));
        set_be32(desc + off + 4, flags);
        set_be32(desc + off + 8, (uint32_t)(e->blk >> 32));
        set_be32(desc + off + 12, tag_checksum(fs, tid, copy));
        off += TAG_SIZE;
        if (i == 0u) {
            memcpy(desc + off, j->jsb.s_uuid, UUID_SIZE);
            off += UUID_SIZE;
        }

        rc = bdev_write(&fs->dev, j->map[j_desc + 1u + i], copy);
    }

    /* Descriptor tail: CRC32C over the whole block with the tail set to 0. */
    if (rc == 0) {
        uint32_t crc = crc32c(j->csum_seed, desc, fs->block_size);

        set_be32(desc + fs->block_size - TAIL_SIZE, crc);
        rc = bdev_write(&fs->dev, j->map[j_desc], desc);
    }
    free(desc);
    free(copy);
    return rc;
}

static int write_commit_block(struct fs *fs, uint32_t tid, uint32_t j_commit)
{
    struct journal *j = &fs->jnl;
    uint8_t *block = calloc(1, fs->block_size);
    struct timespec now;
    uint32_t crc = 0;
    int rc = 0;

    if (block == NULL) {
        return -ENOMEM;
    }
    clock_gettime(CLOCK_REALTIME, &now);
    put_header(block, JBD2_COMMIT_BLOCK, tid);
    set_be64(block + 0x30, (uint64_t)now.tv_sec);
    set_be32(block + 0x38, (uint32_t)now.tv_nsec);

    /* CSUM_V3: chksum type, size and value are 0 while the CRC32C is computed. */
    crc = crc32c(j->csum_seed, block, fs->block_size);
    set_be32(block + 0x10, crc);

    rc = bdev_write(&fs->dev, j->map[j_commit], block);
    free(block);
    return rc;
}

/* Move the committed copies to the checkpoint list. */
static int move_to_checkpoint(struct fs *fs)
{
    struct journal *j = &fs->jnl;
    uint32_t i = 0;
    int rc = 0;

    for (i = 0; i < j->tx.count && rc == 0; i++) {
        rc = bc_list_put(&j->checkpoint, j->tx.items[i].blk, j->tx.items[i].data,
                         fs->block_size);
    }
    return rc;
}

int jnl_commit(struct fs *fs)
{
    struct journal *j = &fs->jnl;
    uint32_t per = tags_per_descriptor(fs);
    uint32_t count = j->tx.count;
    uint32_t needed = 0;
    uint32_t tid = j->next_tid;
    uint32_t pos = 0;
    uint32_t done = 0;
    int rc = 0;

    if (!j->in_tx) {
        return 0;
    }
    if (count == 0u) {
        end_transaction(j);
        return 0;
    }

    /* ensure_space (2.4): a transaction must fit; checkpoint first if the log is full. */
    needed = jnl_blocks_needed(fs, count);
    if (needed > j->maxlen - j->first) {
        LOG_ERR("journal: transaction of %u blocks does not fit in the log", count);
        jnl_abort(fs);
        return -ENOSPC;
    }
    if (j->head + needed > j->maxlen) {
        rc = jnl_checkpoint(fs);
        if (rc < 0) {
            jnl_abort(fs);
            return rc;
        }
    }

    /* Ordered mode: the data blocks are on disk before the commit. */
    rc = bdev_flush(&fs->dev);
    if (rc < 0) {
        LOG_ERR("journal: data flush before transaction %u failed: %d", tid, rc);
        jnl_abort(fs);
        return rc;
    }
    jnl_crash_point(fs, "data");

    /*
     * The log was empty: it starts at this transaction. This is written BEFORE the
     * commit block, as JBD2 does. The presentation's pseudocode writes it after the
     * commit; a crash between the two would leave a complete transaction with
     * s_start = 0, and recovery would ignore it (found by t_crash_points.sh, case C).
     * A crash after this write and before the commit is harmless: recovery finds a
     * descriptor without a commit block and replays nothing. If this write fails,
     * the journal is marked failed below, so no later commit trusts s_start.
     */
    if (be32(j->jsb.s_start) == 0u) {
        set_be32(&j->jsb.s_start, j->head);
        set_be32(&j->jsb.s_sequence, tid);
        rc = jsb_write(fs);
    }

    /* Descriptor + copies, as many descriptors as needed. */
    pos = j->head;
    while (rc == 0 && done < count) {
        uint32_t n = count - done;

        if (n > per) {
            n = per;
        }
        rc = write_descriptor_and_copies(fs, tid, pos, done, n);
        pos = pos + 1u + n;
        done = done + n;
    }

    /* Barrier 1, the commit block (the atomic switch), barrier 2. */
    if (rc == 0) {
        rc = bdev_flush(&fs->dev);
    }
    jnl_crash_point(fs, "descriptor");
    if (rc == 0) {
        rc = write_commit_block(fs, tid, pos);
    }
    if (rc == 0) {
        rc = bdev_flush(&fs->dev);
    }
    jnl_crash_point(fs, "commit");
    if (rc < 0) {
        /* A commit block may or may not be on disk: never reuse this place or tid. */
        jnl_fail(fs, tid, rc);
        jnl_abort(fs);
        return rc;
    }
    j->head = pos + 1u;
    rc = move_to_checkpoint(fs);
    j->next_tid = tid + 1u;
    end_transaction(j);
    if (rc < 0) {
        /* The log on disk is complete; replaying it at the next mount finishes it. */
        jnl_fail(fs, tid, rc);
        return rc;
    }
    LOG_DEBUG("journal: committed transaction %u (%u blocks)", tid, count);
    if (j->eager_checkpoint && jnl_checkpoint(fs) < 0) {
        /* The operation is committed; the blocks stay for the next checkpoint. */
        LOG_WARN("journal: eager checkpoint after transaction %u failed", tid);
    }
    return 0;
}
