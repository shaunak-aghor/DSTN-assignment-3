#include "file.h"
#include "blockdev.h"
#include "extent.h"
#include "fs.h"
#include "inode.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>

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
