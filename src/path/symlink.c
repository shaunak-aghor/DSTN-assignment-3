#include "namei.h"
#include "byteorder.h"
#include "ext4_disk.h"
#include "file.h"
#include "fs.h"
#include "inode.h"
#include "log.h"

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
