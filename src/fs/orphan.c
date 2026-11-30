#include "orphan.h"
#include "byteorder.h"
#include "ext4_disk.h"
#include "extent.h"
#include "file.h"
#include "fs.h"
#include "inode.h"
#include "journal.h"
#include "log.h"
#include "super.h"

#include <stdlib.h>

int orphan_add(struct fs *fs, uint32_t ino)
{
    struct ext4_inode inode;
    uint32_t head = le32(fs->sb.s_last_orphan);
    int rc = inode_read(fs, ino, &inode);

    if (rc < 0) {
        return rc;
    }
    /* The new orphan points to the old head; the superblock points to it. */
    set_le32(&inode.i_dtime, head);
    rc = inode_write(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }
    set_le32(&fs->sb.s_last_orphan, ino);
    return sb_write(fs);
}

int orphan_del(struct fs *fs, uint32_t ino)
{
    struct ext4_inode inode;
    struct ext4_inode prev_inode;
    uint32_t cur = le32(fs->sb.s_last_orphan);
    uint32_t prev = 0;
    uint32_t steps = 0;
    uint32_t limit = le32(fs->sb.s_inodes_count);
    uint32_t next = 0;
    int rc = 0;

    /* Find ino in the list and remember the orphan before it. */
    while (cur != 0u && cur != ino && steps < limit) {
        rc = inode_read(fs, cur, &inode);
        if (rc < 0) {
            return rc;
        }
        prev = cur;
        cur = le32(inode.i_dtime);
        steps++;
    }
    if (cur != ino) {
        return -ENOENT;
    }

    rc = inode_read(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }
    next = le32(inode.i_dtime);
    set_le32(&inode.i_dtime, 0u);
    rc = inode_write(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }

    if (prev == 0u) {
        set_le32(&fs->sb.s_last_orphan, next);
        return sb_write(fs);
    }
    rc = inode_read(fs, prev, &prev_inode);
    if (rc < 0) {
        return rc;
    }
    set_le32(&prev_inode.i_dtime, next);
    return inode_write(fs, prev, &prev_inode);
}

/* Finish one orphan: delete it, or cut it to i_size (an unfinished truncate). */
static int finish_orphan(struct fs *fs, uint32_t ino, struct ext4_inode *inode)
{
    uint64_t size = inode_size(inode);
    uint64_t keep = (size + fs->block_size - 1u) / fs->block_size;
    int rc = 0;

    set_le32(&inode->i_dtime, 0u);
    if (le16(inode->i_links_count) == 0u) {
        rc = inode_write(fs, ino, inode);
        if (rc < 0) {
            return rc;
        }
        LOG_INFO("orphan: deleting inode %u", ino);
        return file_release(fs, ino, inode_is_dir(inode));
    }

    LOG_INFO("orphan: cutting inode %u to %llu bytes", ino, (unsigned long long)size);
    if (inode_uses_extents(inode) && keep <= UINT32_MAX) {
        rc = ext_remove_from(fs, ino, inode, (uint32_t)keep);
        if (rc < 0) {
            return rc;
        }
    }
    return inode_write(fs, ino, inode);
}

int orphan_cleanup(struct fs *fs, uint32_t *count)
{
    struct ext4_inode inode;
    uint32_t limit = le32(fs->sb.s_inodes_count);
    uint32_t first_ino = le32(fs->sb.s_first_ino);
    uint32_t ino = le32(fs->sb.s_last_orphan);
    uint32_t next = 0;
    int rc = 0;

    *count = 0;
    /*
     * Moving the head and finishing the inode must be one atomic step, which only the
     * journal gives. Without one, leave the list to e2fsck instead of losing an inode.
     */
    if (ino != 0u && !fs->jnl.loaded) {
        LOG_ERR("orphan: the image has orphans but no journal; run e2fsck first");
        return -EIO;
    }
    while (ino != 0u) {
        if (ino < first_ino || ino > limit || *count >= limit) {
            LOG_ERR("orphan: invalid inode %u in the orphan list; stopping", ino);
            return -EIO;
        }
        /* One transaction: the head moves to the next inode, and this one is finished. */
        rc = jnl_begin(fs);
        if (rc < 0) {
            return rc;
        }
        rc = inode_read(fs, ino, &inode);
        if (rc == 0) {
            next = le32(inode.i_dtime);
            set_le32(&fs->sb.s_last_orphan, next);
            rc = sb_write(fs);
        }
        if (rc == 0) {
            rc = finish_orphan(fs, ino, &inode);
        }
        if (rc < 0) {
            jnl_abort(fs);
            return rc;
        }
        rc = jnl_commit(fs);
        if (rc < 0) {
            return rc;
        }
        *count = *count + 1u;
        ino = next;
    }
    return 0;
}

/* Position of ino in the open-inode table, or -1. */
static int find_open(const struct fs *fs, uint32_t ino)
{
    uint32_t i = 0;

    for (i = 0; i < fs->open_count; i++) {
        if (fs->open_inodes[i].ino == ino) {
            return (int)i;
        }
    }
    return -1;
}

int orphan_note_open(struct fs *fs, uint32_t ino)
{
    struct open_inode *table = NULL;
    uint32_t new_capacity = 0;
    int pos = find_open(fs, ino);

    if (pos >= 0) {
        fs->open_inodes[pos].count++;
        return 0;
    }
    if (fs->open_count == fs->open_capacity) {
        new_capacity = fs->open_capacity * 2u;
        if (new_capacity == 0u) {
            new_capacity = 16u;
        }
        table = realloc(fs->open_inodes, (size_t)new_capacity * sizeof(*table));
        if (table == NULL) {
            return -ENOMEM;
        }
        fs->open_inodes = table;
        fs->open_capacity = new_capacity;
    }
    fs->open_inodes[fs->open_count].ino = ino;
    fs->open_inodes[fs->open_count].count = 1u;
    fs->open_count++;
    return 0;
}

bool orphan_note_close(struct fs *fs, uint32_t ino)
{
    int pos = find_open(fs, ino);
    uint32_t last = 0;

    if (pos < 0) {
        return true;
    }
    fs->open_inodes[pos].count--;
    if (fs->open_inodes[pos].count > 0u) {
        return false;
    }
    /* Remove the entry: move the last one into its place. */
    last = fs->open_count - 1u;
    fs->open_inodes[pos] = fs->open_inodes[last];
    fs->open_count = last;
    return true;
}

bool orphan_is_open(const struct fs *fs, uint32_t ino)
{
    return find_open(fs, ino) >= 0;
}
