/*
 * Journal recovery: PASS_SCAN, PASS_REVOKE, PASS_REPLAY (presentation 2.5).
 *
 * The log can come from this program (CSUM_V3, 16-byte tags) or from Linux, so
 * the older tag format (8 or 12 bytes, no checksum) is read too.
 */
#include "recovery.h"
#include "blockdev.h"
#include "byteorder.h"
#include "crc32c.h"
#include "fs.h"
#include "jbd2_disk.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>

#define JSB_SIZE 1024u
#define HEADER_SIZE 12u
#define UUID_SIZE 16u
#define TAIL_SIZE 4u
#define REVOKE_HEADER_SIZE 16u

/* What recovery needs to know about the log. */
struct log_info {
    const uint64_t *map;
    uint32_t maxlen;
    uint32_t first;
    uint32_t block_size;
    bool csum_v3;
    bool is_64bit;
    uint32_t tag_size;
    uint32_t csum_seed;
};

/* One revoke record: home block and the highest sequence number that revoked it. */
struct revoke {
    uint64_t blk;
    uint32_t seq;
};

struct revoke_table {
    struct revoke *items;
    uint32_t count;
    uint32_t capacity;
};

/* next(j) of the presentation: j + 1, or s_first after the last block. */
static uint32_t log_next(const struct log_info *log, uint32_t j)
{
    if (j + 1u >= log->maxlen) {
        return log->first;
    }
    return j + 1u;
}

static int read_log_block(struct fs *fs, const struct log_info *log, uint32_t j, uint8_t *buf)
{
    return bdev_read(&fs->dev, log->map[j], buf);
}

/* A journal block of the given type and sequence number (header check only). */
static bool is_log_block(const uint8_t *buf, uint32_t *type, uint32_t *seq)
{
    if (be32_at(buf) != JBD2_MAGIC_NUMBER) {
        return false;
    }
    *type = be32_at(buf + 4);
    *seq = be32_at(buf + 8);
    return true;
}

/* CSUM_V3: CRC32C of a block whose 4-byte checksum field at off is taken as 0. */
static bool block_checksum_ok(const struct log_info *log, uint8_t *buf, uint32_t off)
{
    uint32_t stored = be32_at(buf + off);
    uint32_t crc = 0;

    set_be32(buf + off, 0u);
    crc = crc32c(log->csum_seed, buf, log->block_size);
    set_be32(buf + off, stored);
    return crc == stored;
}

/*
 * Walk the tags of a descriptor block. For each tag, call visit (if not NULL) with
 * the tag's position i, home block, flags and stored checksum. Returns the number
 * of tags (= logged blocks that follow the descriptor).
 */
typedef int (*tag_visit_fn)(void *arg, uint32_t i, uint64_t home, uint32_t flags,
                            uint32_t checksum);

static uint32_t walk_tags(const struct log_info *log, const uint8_t *desc, tag_visit_fn visit,
                          void *arg, int *visit_rc)
{
    uint32_t end = log->block_size;
    uint32_t off = HEADER_SIZE;
    uint32_t n = 0;

    if (log->csum_v3) {
        end = end - TAIL_SIZE;
    }
    *visit_rc = 0;
    while (off + log->tag_size <= end) {
        uint64_t home = be32_at(desc + off);
        uint32_t flags = 0;
        uint32_t checksum = 0;

        if (log->tag_size == 16u) {
            /* journal_block_tag3_t: blocknr, flags (32 bits), blocknr_high, checksum. */
            flags = be32_at(desc + off + 4);
            home = home | ((uint64_t)be32_at(desc + off + 8) << 32);
            checksum = be32_at(desc + off + 12);
        } else {
            /* journal_block_tag_t: blocknr, checksum (16), flags (16), [blocknr_high]. */
            flags = be16_at(desc + off + 6);
            if (log->is_64bit) {
                home = home | ((uint64_t)be32_at(desc + off + 8) << 32);
            }
        }
        if (visit != NULL && *visit_rc == 0) {
            *visit_rc = visit(arg, n, home, flags, checksum);
        }
        n++;
        off += log->tag_size;
        if ((flags & JBD2_FLAG_SAME_UUID) == 0u) {
            off += UUID_SIZE;
        }
        if ((flags & JBD2_FLAG_LAST_TAG) != 0u) {
            break;
        }
    }
    return n;
}

/* ------------------------------------------------------------ PASS_SCAN */

/*
 * Follow the log from start with sequence seq. Returns the number of complete
 * transactions; a transaction is complete if and only if its commit block is at
 * the expected position, with the expected sequence and a correct checksum (2.3).
 */
static int pass_scan(struct fs *fs, const struct log_info *log, uint32_t start, uint32_t seq,
                     uint32_t *complete)
{
    uint8_t *buf = malloc(log->block_size);
    uint32_t j = start;
    uint32_t expected = seq;
    uint32_t steps = 0;
    int rc = 0;

    if (buf == NULL) {
        return -ENOMEM;
    }
    *complete = 0;
    while (steps < log->maxlen) {
        uint32_t type = 0;
        uint32_t bseq = 0;
        int visit_rc = 0;

        rc = read_log_block(fs, log, j, buf);
        if (rc < 0 || !is_log_block(buf, &type, &bseq) || bseq != expected) {
            break;
        }
        if (type == JBD2_DESCRIPTOR_BLOCK) {
            uint32_t n = 0;
            uint32_t k = 0;

            if (log->csum_v3 && !block_checksum_ok(log, buf, log->block_size - TAIL_SIZE)) {
                break;
            }
            n = walk_tags(log, buf, NULL, NULL, &visit_rc);
            for (k = 0; k <= n; k++) {
                j = log_next(log, j);
            }
            steps = steps + n + 1u;
        } else if (type == JBD2_COMMIT_BLOCK) {
            if (log->csum_v3 && !block_checksum_ok(log, buf, 0x10u)) {
                break;
            }
            *complete = *complete + 1u;
            expected++;
            j = log_next(log, j);
            steps++;
        } else if (type == JBD2_REVOKE_BLOCK) {
            j = log_next(log, j);
            steps++;
        } else {
            break;
        }
    }
    free(buf);
    if (rc < 0) {
        return rc;
    }
    return 0;
}

/* ------------------------------------------------------------ PASS_REVOKE */

/* True if sequence a is b or later; sequences wrap around at 2^32, as in JBD2. */
static bool seq_at_or_after(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) >= 0;
}

static int revoke_add(struct revoke_table *table, uint64_t blk, uint32_t seq)
{
    struct revoke *items = NULL;
    uint32_t new_capacity = 0;
    uint32_t i = 0;

    for (i = 0; i < table->count; i++) {
        if (table->items[i].blk == blk) {
            if (seq_at_or_after(seq, table->items[i].seq)) {
                table->items[i].seq = seq;
            }
            return 0;
        }
    }
    if (table->count == table->capacity) {
        new_capacity = table->capacity * 2u;
        if (new_capacity == 0u) {
            new_capacity = 32u;
        }
        items = realloc(table->items, (size_t)new_capacity * sizeof(*items));
        if (items == NULL) {
            return -ENOMEM;
        }
        table->items = items;
        table->capacity = new_capacity;
    }
    table->items[table->count].blk = blk;
    table->items[table->count].seq = seq;
    table->count++;
    return 0;
}

/* True if blk is revoked by transaction seq or a later one. */
static bool is_revoked(const struct revoke_table *table, uint64_t blk, uint32_t seq)
{
    uint32_t i = 0;

    for (i = 0; i < table->count; i++) {
        if (table->items[i].blk == blk && seq_at_or_after(table->items[i].seq, seq)) {
            return true;
        }
    }
    return false;
}

/* Read the records of one revoke block into the table. */
static int read_revoke_block(const struct log_info *log, const uint8_t *buf, uint32_t seq,
                             struct revoke_table *table)
{
    uint32_t used = be32_at(buf + 12);
    uint32_t record_size = 4u;
    uint32_t off = REVOKE_HEADER_SIZE;
    int rc = 0;

    if (log->is_64bit) {
        record_size = 8u;
    }
    if (used > log->block_size) {
        return -EIO;
    }
    while (off + record_size <= used && rc == 0) {
        uint64_t blk = be32_at(buf + off);

        if (record_size == 8u) {
            blk = (blk << 32) | be32_at(buf + off + 4);
        }
        rc = revoke_add(table, blk, seq);
        off += record_size;
    }
    return rc;
}

static int pass_revoke(struct fs *fs, const struct log_info *log, uint32_t start, uint32_t seq,
                       uint32_t complete, struct revoke_table *table)
{
    uint8_t *buf = malloc(log->block_size);
    uint32_t j = start;
    uint32_t done = 0;
    uint32_t cur = seq;
    int rc = 0;

    if (buf == NULL) {
        return -ENOMEM;
    }
    while (done < complete && rc == 0) {
        uint32_t type = 0;
        uint32_t bseq = 0;
        int visit_rc = 0;

        rc = read_log_block(fs, log, j, buf);
        if (rc < 0 || !is_log_block(buf, &type, &bseq)) {
            rc = -EIO;
            break;
        }
        if (type == JBD2_DESCRIPTOR_BLOCK) {
            uint32_t n = walk_tags(log, buf, NULL, NULL, &visit_rc);
            uint32_t k = 0;

            for (k = 0; k <= n; k++) {
                j = log_next(log, j);
            }
        } else if (type == JBD2_REVOKE_BLOCK) {
            /* A bad revoke block in a complete transaction: replaying could undo a free. */
            if (log->csum_v3 && !block_checksum_ok(log, buf, log->block_size - TAIL_SIZE)) {
                LOG_ERR("recovery: bad checksum of the revoke block at log block %u", j);
                rc = -EIO;
                break;
            }
            rc = read_revoke_block(log, buf, cur, table);
            j = log_next(log, j);
        } else {
            done++;
            cur++;
            j = log_next(log, j);
        }
    }
    free(buf);
    return rc;
}

/* ------------------------------------------------------------ PASS_REPLAY */

struct replay_ctx {
    struct fs *fs;
    const struct log_info *log;
    const struct revoke_table *revokes;
    uint32_t seq;
    uint32_t desc_j;
    uint8_t *copy;
    uint32_t written;
    uint32_t skipped;
};

/* Write one logged copy home, unless it is revoked or its checksum is wrong. */
static int replay_tag(void *arg, uint32_t i, uint64_t home, uint32_t flags, uint32_t checksum)
{
    struct replay_ctx *ctx = (struct replay_ctx *)arg;
    const struct log_info *log = ctx->log;
    uint32_t j = ctx->desc_j;
    uint32_t k = 0;
    int rc = 0;

    for (k = 0; k <= i; k++) {
        j = log_next(log, j);
    }
    if (is_revoked(ctx->revokes, home, ctx->seq)) {
        ctx->skipped++;
        return 0;
    }
    rc = read_log_block(ctx->fs, log, j, ctx->copy);
    if (rc < 0) {
        return rc;
    }
    if (log->csum_v3) {
        uint8_t seq_be[4];
        uint32_t crc = 0;

        set_be32(seq_be, ctx->seq);
        crc = crc32c(log->csum_seed, seq_be, sizeof(seq_be));
        crc = crc32c(crc, ctx->copy, log->block_size);
        if (crc != checksum) {
            /* The transaction is committed, so a bad copy means the log is damaged. */
            LOG_ERR("recovery: bad checksum of the copy of block %llu in transaction %u",
                    (unsigned long long)home, ctx->seq);
            return -EIO;
        }
    }
    /* Undo the escape: the first 4 bytes were the magic number (2.3). */
    if ((flags & JBD2_FLAG_ESCAPE) != 0u) {
        set_be32(ctx->copy, JBD2_MAGIC_NUMBER);
    }
    rc = bdev_write(&ctx->fs->dev, home, ctx->copy);
    if (rc == 0) {
        ctx->written++;
    }
    return rc;
}

static int pass_replay(struct fs *fs, const struct log_info *log, uint32_t start, uint32_t seq,
                       uint32_t complete, const struct revoke_table *revokes)
{
    uint8_t *buf = malloc(log->block_size);
    struct replay_ctx ctx;
    uint32_t j = start;
    uint32_t done = 0;
    int rc = 0;

    ctx.copy = malloc(log->block_size);
    if (buf == NULL || ctx.copy == NULL) {
        free(buf);
        free(ctx.copy);
        return -ENOMEM;
    }
    ctx.fs = fs;
    ctx.log = log;
    ctx.revokes = revokes;
    ctx.seq = seq;
    ctx.written = 0;
    ctx.skipped = 0;

    while (done < complete && rc == 0) {
        uint32_t type = 0;
        uint32_t bseq = 0;
        int visit_rc = 0;

        rc = read_log_block(fs, log, j, buf);
        if (rc < 0 || !is_log_block(buf, &type, &bseq)) {
            rc = -EIO;
            break;
        }
        if (type == JBD2_DESCRIPTOR_BLOCK) {
            uint32_t n = 0;
            uint32_t k = 0;

            ctx.desc_j = j;
            n = walk_tags(log, buf, replay_tag, &ctx, &visit_rc);
            rc = visit_rc;
            for (k = 0; k <= n; k++) {
                j = log_next(log, j);
            }
        } else if (type == JBD2_REVOKE_BLOCK) {
            j = log_next(log, j);
        } else {
            done++;
            ctx.seq++;
            j = log_next(log, j);
        }
    }
    LOG_INFO("recovery: %u blocks written home, %u skipped", ctx.written, ctx.skipped);
    free(buf);
    free(ctx.copy);
    return rc;
}

/* ------------------------------------------------------------ entry */

static int write_empty_jsb(struct fs *fs, const struct log_info *log, uint8_t *block,
                           uint32_t next_seq)
{
    journal_superblock_t jsb;
    uint32_t crc = 0;
    int rc = 0;

    memcpy(&jsb, block, JSB_SIZE);
    set_be32(&jsb.s_start, 0u);
    set_be32(&jsb.s_sequence, next_seq);
    if (log->csum_v3) {
        jsb.s_checksum = 0;
        crc = crc32c(~0u, &jsb, sizeof(jsb));
        set_be32(&jsb.s_checksum, crc);
    }
    memcpy(block, &jsb, JSB_SIZE);
    rc = bdev_write(&fs->dev, log->map[0], block);
    if (rc == 0) {
        rc = bdev_flush(&fs->dev);
    }
    return rc;
}

int jnl_recover(struct fs *fs, const uint64_t *map, uint32_t count, uint32_t *replayed)
{
    struct log_info log;
    struct revoke_table revokes = {NULL, 0, 0};
    journal_superblock_t jsb;
    uint8_t *block = malloc(fs->block_size);
    uint32_t incompat = 0;
    uint32_t start = 0;
    uint32_t seq = 0;
    uint32_t complete = 0;
    int rc = 0;

    *replayed = 0;
    if (block == NULL) {
        return -ENOMEM;
    }
    rc = bdev_read(&fs->dev, map[0], block);
    if (rc < 0) {
        free(block);
        return rc;
    }
    memcpy(&jsb, block, JSB_SIZE);
    if (be32(jsb.s_header.h_magic) != JBD2_MAGIC_NUMBER || be32(jsb.s_maxlen) > count ||
        be32(jsb.s_blocksize) != fs->block_size || be32(jsb.s_first) == 0u) {
        LOG_ERR("recovery: bad journal superblock");
        free(block);
        return -EIO;
    }

    start = be32(jsb.s_start);
    seq = be32(jsb.s_sequence);
    if (start == 0u) {
        free(block);
        return 0;
    }

    /* Check the superblock and the features before anything is written. */
    incompat = be32(jsb.s_feature_incompat);
    if ((incompat & ~JNL_KNOWN_INCOMPAT) != 0u) {
        LOG_ERR("recovery: unsupported journal features 0x%x", incompat);
        free(block);
        return -ENOTSUP;
    }
    if ((incompat & JBD2_FEATURE_INCOMPAT_CSUM_V3) != 0u && !jnl_jsb_checksum_ok(&jsb)) {
        LOG_ERR("recovery: journal superblock checksum mismatch");
        free(block);
        return -EIO;
    }
    log.map = map;
    log.maxlen = be32(jsb.s_maxlen);
    log.first = be32(jsb.s_first);
    log.block_size = fs->block_size;
    log.csum_v3 = (incompat & JBD2_FEATURE_INCOMPAT_CSUM_V3) != 0u;
    log.is_64bit = (incompat & JBD2_FEATURE_INCOMPAT_64BIT) != 0u;
    log.tag_size = 8u;
    if (log.csum_v3) {
        log.tag_size = 16u;
    } else if (log.is_64bit) {
        log.tag_size = 12u;
    }
    log.csum_seed = crc32c(~0u, jsb.s_uuid, UUID_SIZE);
    if (start < log.first || start >= log.maxlen) {
        LOG_ERR("recovery: s_start %u is outside the log", start);
        free(block);
        return -EIO;
    }

    rc = pass_scan(fs, &log, start, seq, &complete);
    if (rc == 0) {
        rc = pass_revoke(fs, &log, start, seq, complete, &revokes);
    }
    if (rc == 0) {
        rc = pass_replay(fs, &log, start, seq, complete, &revokes);
    }
    if (rc == 0) {
        rc = bdev_flush(&fs->dev);
    }
    if (rc == 0) {
        rc = write_empty_jsb(fs, &log, block, seq + complete);
    }
    LOG_INFO("recovery: log from block %u, sequence %u: %u complete transactions", start, seq,
             complete);
    free(revokes.items);
    free(block);
    *replayed = complete;
    return rc;
}
