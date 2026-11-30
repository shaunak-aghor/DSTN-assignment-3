#include "file.h"
#include "alloc.h"
#include "blockdev.h"
#include "byteorder.h"
#include "extent.h"
#include "fs.h"
#include "inode.h"
#include "log.h"
#include "super.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

ssize_t file_read(struct fs *fs, uint32_t ino, void *buf, size_t size, uint64_t off)
{
    struct ext4_inode inode;
    uint64_t fsize = 0;
    size_t to_read = 0;
    size_t done = 0;
    uint8_t *dst = (uint8_t *)buf;
    uint8_t *blk_buf = NULL;
    uint64_t last_byte = 0;
    uint64_t last_lblk = 0;
    int rc = 0;

    rc = inode_read(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }

    if (inode_is_dir(&inode)) {
        return -EISDIR;
    }

    fsize = inode_size(&inode);
    if (off >= fsize || size == 0u) {
        return 0;
    }

    if (size > fsize - off) {
        to_read = (size_t)(fsize - off);
    } else {
        to_read = size;
    }

    /* Logical block numbers are 32 bits (1.3); check the whole range before writing buf. */
    last_byte = off + (uint64_t)to_read - 1u;
    last_lblk = last_byte / (uint64_t)fs->block_size;
    if (last_lblk > UINT32_MAX) {
        LOG_ERR("file_read: range past the last logical block for ino=%u", ino);
        return -EFBIG;
    }

    blk_buf = malloc(fs->block_size);
    if (blk_buf == NULL) {
        return -ENOMEM;
    }

    while (done < to_read) {
        uint64_t cur_off = off + (uint64_t)done;
        uint64_t lblk64 = cur_off / (uint64_t)fs->block_size;
        uint32_t lblk = 0;
        size_t blk_off = (size_t)(cur_off % (uint64_t)fs->block_size);
        size_t chunk = (size_t)fs->block_size - blk_off;
        uint64_t pblk = 0;
        uint32_t ext_len = 0;

        lblk = (uint32_t)lblk64;

        if (chunk > to_read - done) {
            chunk = to_read - done;
        }

        rc = ext_map(fs, ino, &inode, lblk, &pblk, &ext_len);
        if (rc < 0) {
            LOG_ERR("file_read: ext_map ino=%u lblk=%u failed: %d", ino, lblk, rc);
            free(blk_buf);
            return rc;
        }

        if (pblk == 0u) {
            memset(dst + done, 0, chunk);
        } else {
            rc = bdev_read(&fs->dev, pblk, blk_buf);
            if (rc < 0) {
                LOG_ERR("file_read: bdev_read pblk=%llu failed: %d",
                        (unsigned long long)pblk, rc);
                free(blk_buf);
                return rc;
            }
            memcpy(dst + done, blk_buf + blk_off, chunk);
        }

        done += chunk;
    }

    free(blk_buf);
    return (ssize_t)done;
}

/* Largest logical block number plus one (logical block numbers are 32 bits). */
#define MAX_LBLK_COUNT 0x100000000ull

static void set_inode_size(struct ext4_inode *inode, uint64_t size)
{
    set_le32(&inode->i_size_lo, (uint32_t)(size & 0xFFFFFFFFu));
    set_le32(&inode->i_size_high, (uint32_t)(size >> 32));
}

/*
 * Set mtime and ctime to now: seconds in the base field, nanoseconds (bits 2..31)
 * and the epoch bits (0..1) in the *_extra field, from the same clock sample, so an
 * old epoch bit cannot move the date (ext4 documentation, "Inode Timestamps").
 */
static void touch_mtime_ctime(struct ext4_inode *inode)
{
    struct timespec now;
    uint64_t sec = 0;
    uint32_t epoch = 0;
    uint32_t extra = 0;

    clock_gettime(CLOCK_REALTIME, &now);
    sec = (uint64_t)now.tv_sec;
    epoch = (uint32_t)((sec >> 32) & 3u);
    extra = ((uint32_t)now.tv_nsec << 2) | epoch;

    set_le32(&inode->i_mtime, (uint32_t)(sec & 0xFFFFFFFFu));
    set_le32(&inode->i_ctime, (uint32_t)(sec & 0xFFFFFFFFu));
    set_le32(&inode->i_mtime_extra, extra);
    set_le32(&inode->i_ctime_extra, extra);
}

/*
 * goal(inode, L) of presentation 1.3: if block L - 1 is mapped to p, the goal is
 * p + 1, so the new blocks continue that extent. Otherwise the first block of the
 * inode's group, so the data is near its inode.
 */
static int choose_goal(struct fs *fs, uint32_t ino, const struct ext4_inode *inode,
                       uint32_t lblk, uint64_t *goal)
{
    uint32_t inodes_per_group = le32(fs->sb.s_inodes_per_group);
    uint32_t group = (ino - 1u) / inodes_per_group;
    uint64_t prev = 0;
    uint32_t len = 0;
    int rc = 0;

    if (lblk > 0u) {
        rc = ext_map(fs, ino, inode, lblk - 1u, &prev, &len);
        if (rc < 0) {
            return rc;
        }
        if (prev != 0u) {
            *goal = prev + 1u;
            return 0;
        }
    }
    *goal = group_first_block(fs, group);
    return 0;
}

/* Count unmapped blocks from lblk on, up to last_lblk, stopping at a mapped block. */
static int count_unmapped(struct fs *fs, uint32_t ino, const struct ext4_inode *inode,
                          uint32_t lblk, uint32_t last_lblk, uint32_t *count)
{
    uint32_t n = 0;
    uint32_t cur = lblk;

    while (cur <= last_lblk && n < EXT_MAX_LEN) {
        uint64_t pblk = 0;
        uint32_t len = 0;
        int rc = ext_map(fs, ino, inode, cur, &pblk, &len);

        if (rc < 0) {
            return rc;
        }
        if (pblk != 0u) {
            break;
        }
        n++;
        if (cur == last_lblk) {
            break;
        }
        cur++;
    }
    *count = n;
    return 0;
}

/*
 * Map logical block lblk, allocating it (and the following unmapped blocks of the
 * write, as one run) if it is a hole. *fresh_until is the first logical block after
 * the newly allocated run; blocks before it in that run have no old data.
 */
static int map_or_allocate(struct fs *fs, uint32_t ino, struct ext4_inode *inode,
                           uint32_t lblk, uint32_t last_lblk, uint64_t *pblk,
                           uint32_t *fresh_from, uint64_t *fresh_until, uint64_t *fresh_start)
{
    uint64_t goal = 0;
    uint64_t start = 0;
    uint32_t want = 0;
    uint32_t got = 0;
    uint32_t len = 0;
    int rc = 0;

    rc = ext_map(fs, ino, inode, lblk, pblk, &len);
    if (rc < 0 || *pblk != 0u) {
        return rc;
    }

    /* Ask for all the blocks the write still needs, so it gets one long extent. */
    rc = count_unmapped(fs, ino, inode, lblk, last_lblk, &want);
    if (rc < 0) {
        return rc;
    }
    rc = choose_goal(fs, ino, inode, lblk, &goal);
    if (rc < 0) {
        return rc;
    }
    rc = balloc(fs, goal, want, &start, &got);
    if (rc < 0) {
        return rc;
    }
    rc = ext_insert(fs, ino, inode, lblk, got, start);
    if (rc < 0) {
        int frc = bfree(fs, start, got);

        if (frc < 0) {
            LOG_ERR("file_write: blocks %llu..%llu stay allocated after an error: %d",
                    (unsigned long long)start, (unsigned long long)(start + got - 1u), frc);
        }
        /*
         * ext_map reports an unwritten (preallocated, e.g. by fallocate on Linux)
         * extent as a hole, so the insert overlaps it. We never create such extents
         * and do not convert them.
         */
        if (rc == -EEXIST) {
            LOG_ERR("file_write: block %u of inode %u is in an unwritten extent; "
                    "writing into preallocated space is not supported", lblk, ino);
            return -EOPNOTSUPP;
        }
        return rc;
    }

    *pblk = start;
    *fresh_from = lblk;
    /* 64 bits: a run that ends at logical block 2^32 must not wrap to 0. */
    *fresh_until = (uint64_t)lblk + got;
    *fresh_start = start;
    return 0;
}

/*
 * A write failed part-way: the blocks of the newly allocated run that were not
 * written yet are mapped into the file but hold old data of other files. Overwrite
 * them with zeros, so the file never shows that data.
 */
static void zero_unwritten_rest(struct fs *fs, uint64_t fresh_start, uint32_t fresh_from,
                                uint64_t fresh_until, uint64_t first_unwritten)
{
    uint8_t *zeros = NULL;
    uint64_t lblk = 0;

    if (first_unwritten < fresh_from || first_unwritten >= fresh_until) {
        return;
    }
    zeros = calloc(1, fs->block_size);
    if (zeros == NULL) {
        LOG_ERR("file_write: cannot clear the unwritten new blocks");
        return;
    }
    for (lblk = first_unwritten; lblk < fresh_until; lblk++) {
        uint64_t pblk = fresh_start + (lblk - fresh_from);

        if (bdev_write(&fs->dev, pblk, zeros) < 0) {
            LOG_ERR("file_write: cannot clear new block %llu", (unsigned long long)pblk);
        }
    }
    free(zeros);
}

ssize_t file_write(struct fs *fs, uint32_t ino, const void *buf, size_t size, uint64_t off)
{
    struct ext4_inode inode;
    const uint8_t *src = (const uint8_t *)buf;
    uint8_t *blk_buf = NULL;
    uint64_t max_bytes = MAX_LBLK_COUNT * (uint64_t)fs->block_size;
    uint64_t end = 0;
    uint64_t last_lblk = 0;
    uint64_t fresh_start = 0;
    uint32_t fresh_from = 0;
    uint64_t fresh_until = 0;
    size_t done = 0;
    int rc = 0;

    if (fs->readonly) {
        return -EROFS;
    }
    if (size == 0u) {
        return 0;
    }
    /* Check the range before adding, so off + size cannot wrap around. */
    if (off >= max_bytes || (uint64_t)size > max_bytes - off) {
        return -EFBIG;
    }
    end = off + (uint64_t)size;
    last_lblk = (end - 1u) / fs->block_size;

    rc = inode_read(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }
    if (inode_is_dir(&inode)) {
        return -EISDIR;
    }

    blk_buf = malloc(fs->block_size);
    if (blk_buf == NULL) {
        return -ENOMEM;
    }

    while (done < size) {
        uint64_t cur = off + (uint64_t)done;
        uint32_t lblk = (uint32_t)(cur / fs->block_size);
        size_t boff = (size_t)(cur % fs->block_size);
        size_t n = (size_t)fs->block_size - boff;
        uint64_t pblk = 0;
        bool fresh = false;

        if (n > size - done) {
            n = size - done;
        }

        rc = map_or_allocate(fs, ino, &inode, lblk, (uint32_t)last_lblk, &pblk, &fresh_from,
                             &fresh_until, &fresh_start);
        if (rc < 0) {
            break;
        }

        /* A new block has no old data: start from zeros. Otherwise keep the old bytes. */
        fresh = lblk >= fresh_from && lblk < fresh_until;
        if (fresh || n == fs->block_size) {
            memset(blk_buf, 0, fs->block_size);
        } else {
            rc = bdev_read(&fs->dev, pblk, blk_buf);
            if (rc < 0) {
                break;
            }
        }
        memcpy(blk_buf + boff, src + done, n);
        rc = bdev_write(&fs->dev, pblk, blk_buf);
        if (rc < 0) {
            break;
        }
        done += n;
    }
    free(blk_buf);

    /*
     * A failed write keeps the new run mapped (an extent leaf on disk may already
     * point to it), but its blocks that were not written are zeroed. With the
     * journal, the operation's transaction is aborted anyway (fsops).
     */
    if (rc < 0 && fresh_until > 0u) {
        uint64_t first_unwritten = (off + (uint64_t)done) / fs->block_size;

        zero_unwritten_rest(fs, fresh_start, fresh_from, fresh_until, first_unwritten);
    }

    /* Record what was written, also after an error part-way (for example -ENOSPC). */
    if (done > 0u) {
        uint64_t written_end = off + (uint64_t)done;

        if (written_end > inode_size(&inode)) {
            set_inode_size(&inode, written_end);
        }
        touch_mtime_ctime(&inode);
    }
    /* Write the inode also when a new run was mapped, so tree and bitmap agree. */
    if (done > 0u || rc == 0 || fresh_until > 0u) {
        int wrc = inode_write(fs, ino, &inode);

        if (wrc < 0) {
            return wrc;
        }
    }
    if (done == 0u && rc < 0) {
        return rc;
    }
    return (ssize_t)done;
}

/* Zero the bytes of the last block after new_size, so a later grow reads zeros there. */
static int zero_tail(struct fs *fs, uint32_t ino, const struct ext4_inode *inode,
                     uint64_t new_size)
{
    uint32_t boff = (uint32_t)(new_size % fs->block_size);
    uint32_t lblk = (uint32_t)(new_size / fs->block_size);
    uint64_t pblk = 0;
    uint32_t len = 0;
    uint8_t *blk_buf = NULL;
    int rc = 0;

    if (boff == 0u) {
        return 0;
    }
    rc = ext_map(fs, ino, inode, lblk, &pblk, &len);
    if (rc < 0 || pblk == 0u) {
        return rc;
    }

    blk_buf = malloc(fs->block_size);
    if (blk_buf == NULL) {
        return -ENOMEM;
    }
    rc = bdev_read(&fs->dev, pblk, blk_buf);
    if (rc == 0) {
        memset(blk_buf + boff, 0, fs->block_size - boff);
        rc = bdev_write(&fs->dev, pblk, blk_buf);
    }
    free(blk_buf);
    return rc;
}

int file_truncate(struct fs *fs, uint32_t ino, uint64_t new_size)
{
    struct ext4_inode inode;
    uint64_t keep = 0;
    int rc = 0;

    if (fs->readonly) {
        return -EROFS;
    }
    /* Check the size before rounding, so the addition cannot wrap around. */
    if (new_size > MAX_LBLK_COUNT * (uint64_t)fs->block_size) {
        return -EFBIG;
    }
    keep = new_size / fs->block_size;
    if (new_size % fs->block_size != 0u) {
        keep = keep + 1u;
    }

    rc = inode_read(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }
    if (inode_is_dir(&inode)) {
        return -EISDIR;
    }

    /* Shrinking: free the blocks after the new end, then zero the tail (1.3). */
    if (new_size < inode_size(&inode)) {
        if (keep < MAX_LBLK_COUNT) {
            rc = ext_remove_from(fs, ino, &inode, (uint32_t)keep);
            if (rc < 0) {
                return rc;
            }
        }
        rc = zero_tail(fs, ino, &inode, new_size);
        if (rc < 0) {
            return rc;
        }
    }

    set_inode_size(&inode, new_size);
    touch_mtime_ctime(&inode);
    return inode_write(fs, ino, &inode);
}

int file_release(struct fs *fs, uint32_t ino, bool is_dir)
{
    struct ext4_inode inode;
    int rc = inode_read(fs, ino, &inode);

    if (rc < 0) {
        return rc;
    }
    if (inode_uses_extents(&inode)) {
        rc = ext_remove_from(fs, ino, &inode, 0u);
        if (rc < 0) {
            return rc;
        }
    }
    set_le16(&inode.i_links_count, 0u);
    set_inode_size(&inode, 0u);
    rc = inode_write(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }
    return ifree(fs, ino, is_dir);
}
