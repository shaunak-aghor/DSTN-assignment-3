#include "namei.h"
#include "alloc.h"
#include "blockdev.h"
#include "byteorder.h"
#include "dir.h"
#include "extent.h"
#include "ext4_disk.h"
#include "file.h"
#include "fs.h"
#include "inode.h"
#include "log.h"
#include "super.h"

#include <stdlib.h>
#include <string.h>

/* A fast symlink stores its target in the 60 bytes of i_block (1.4). */
#define FAST_SYMLINK_MAX 60u

int do_readlink(struct fs *fs, uint32_t ino, char *buf, size_t size)
{
    struct ext4_inode inode;
    uint64_t target_len = 0;
    size_t copy_len = 0;
    char *target = NULL;
    ssize_t got = 0;
    int rc = 0;

    if (size == 0u) {
        return -EINVAL;
    }

    rc = inode_read(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }
    if (!inode_is_symlink(&inode)) {
        return -EINVAL;
    }

    /* The target is not NUL-terminated on disk; its length is i_size. */
    target_len = inode_size(&inode);
    if (target_len == 0u || target_len >= fs->block_size) {
        LOG_ERR("readlink: bad target length %llu in inode %u",
                (unsigned long long)target_len, ino);
        return -EIO;
    }

    target = malloc((size_t)target_len);
    if (target == NULL) {
        return -ENOMEM;
    }

    /* Test the flags, not only the size: EXTENTS set means a slow link (1.4). */
    if (inode_uses_extents(&inode)) {
        got = file_read(fs, ino, target, (size_t)target_len, 0u);
        if (got < 0) {
            free(target);
            return (int)got;
        }
        if ((uint64_t)got != target_len) {
            LOG_ERR("readlink: short read of slow symlink inode %u", ino);
            free(target);
            return -EIO;
        }
    } else {
        if (target_len >= FAST_SYMLINK_MAX) {
            LOG_ERR("readlink: fast symlink inode %u is too long (%llu)",
                    ino, (unsigned long long)target_len);
            free(target);
            return -EIO;
        }
        memcpy(target, inode.i_block, (size_t)target_len);
    }

    copy_len = (size_t)target_len;
    if (copy_len > size - 1u) {
        copy_len = size - 1u;
    }
    memcpy(buf, target, copy_len);
    buf[copy_len] = '\0';
    free(target);

    return (int)target_len;
}

/* Slow link: store the target in one new data block mapped by an extent (1.4). */
static int write_slow_target(struct fs *fs, uint32_t ino, struct ext4_inode *inode,
                             const char *target, size_t len)
{
    uint32_t inodes_per_group = le32(fs->sb.s_inodes_per_group);
    uint32_t group = (ino - 1u) / inodes_per_group;
    uint64_t goal = group_first_block(fs, group);
    uint64_t blk = 0;
    uint32_t got = 0;
    uint8_t *buf = NULL;
    int rc = 0;

    buf = calloc(1, fs->block_size);
    if (buf == NULL) {
        return -ENOMEM;
    }
    rc = balloc(fs, goal, 1u, &blk, &got);
    if (rc < 0) {
        free(buf);
        return rc;
    }
    memcpy(buf, target, len);
    rc = bdev_write(&fs->dev, blk, buf);
    free(buf);
    if (rc == 0) {
        ext_init_root(inode);
        rc = ext_insert(fs, ino, inode, 0u, 1u, blk);
    }
    if (rc < 0) {
        bfree(fs, blk, 1u);
    }
    return rc;
}

int do_symlink(struct fs *fs, const char *target, const char *link_path, uint32_t uid,
               uint32_t gid)
{
    char name[NAMEI_NAME_MAX + 1u];
    struct ext4_inode inode;
    size_t len = strlen(target);
    uint32_t parent = 0;
    uint32_t existing = 0;
    uint32_t ino = 0;
    int cleanup = 0;
    int rc = 0;

    if (len == 0u) {
        return -ENOENT;
    }
    if (len >= fs->block_size) {
        return -ENAMETOOLONG;
    }
    rc = namei_parent(fs, link_path, &parent, name);
    if (rc < 0) {
        return rc;
    }
    rc = dir_lookup(fs, parent, name, &existing);
    if (rc == 0) {
        return -EEXIST;
    }
    if (rc != -ENOENT) {
        return rc;
    }
    /* "link/" names a directory, and symlink never makes one. */
    if (namei_has_trailing_slash(link_path)) {
        return -ENOENT;
    }

    rc = ialloc(fs, parent, false, &ino);
    if (rc < 0) {
        return rc;
    }
    inode_init_new(&inode, (uint16_t)(0xA000u | 0777u), uid, gid, 1u);
    set_le32(&inode.i_size_lo, (uint32_t)len);

    if (len < FAST_SYMLINK_MAX) {
        /* Fast: the target in i_block, zero padded; no flags, no blocks. */
        memcpy(inode.i_block, target, len);
    } else {
        rc = write_slow_target(fs, ino, &inode, target, len);
    }
    if (rc == 0) {
        rc = inode_write(fs, ino, &inode);
    }
    if (rc == 0) {
        rc = dir_add(fs, parent, name, ino, EXT4_FT_SYMLINK);
    }
    if (rc < 0) {
        LOG_ERR("symlink: %s failed: %d", link_path, rc);
        /* dir_add is the last step, so no entry names ino here. */
        if (inode_uses_extents(&inode)) {
            cleanup = ext_remove_from(fs, ino, &inode, 0u);
        }
        if (cleanup < 0) {
            /* Keep the inode: freeing it would orphan blocks it still maps. */
            return rc;
        }
        set_le16(&inode.i_links_count, 0u);
        inode_write(fs, ino, &inode);
        ifree(fs, ino, false);
        return rc;
    }
    return 0;
}
