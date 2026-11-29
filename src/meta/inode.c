#include "inode.h"
#include "blockdev.h"
#include "byteorder.h"
#include "csum.h"
#include "fs.h"
#include "log.h"
#include "super.h"

#include <stdlib.h>
#include <string.h>

#define EXT4_S_IFMT  0xF000u
#define EXT4_S_IFDIR 0x4000u
#define EXT4_S_IFREG 0x8000u
#define EXT4_S_IFLNK 0xA000u

int inode_read(struct fs *fs, uint32_t ino, struct ext4_inode *out)
{
    uint32_t inodes_count = le32(fs->sb.s_inodes_count);
    uint32_t inodes_per_group = le32(fs->sb.s_inodes_per_group);
    uint32_t index_total = 0;
    uint32_t group = 0;
    uint32_t index = 0;
    uint32_t byte_offset = 0;
    uint32_t table_start = 0;
    uint32_t block = 0;
    uint32_t offset_in_block = 0;
    uint8_t *blk_buf = NULL;
    struct ext4_inode tmp;
    size_t copy_len = 0;
    int rc = 0;

    if (ino == 0u || ino > inodes_count) {
        LOG_ERR("inode: invalid inode number %u", ino);
        return -EINVAL;
    }

    index_total = ino - 1u;
    group = index_total / inodes_per_group;
    index = index_total % inodes_per_group;
    byte_offset = index * fs->inode_size;
    table_start = gd_inode_table(fs, group);
    if (table_start == 0u) {
        LOG_ERR("inode: missing inode table for group %u", group);
        return -EIO;
    }

    block = table_start + byte_offset / fs->block_size;
    offset_in_block = byte_offset % fs->block_size;

    blk_buf = malloc(fs->block_size);
    if (blk_buf == NULL) {
        return -ENOMEM;
    }

    rc = bdev_read(&fs->dev, block, blk_buf);
    if (rc < 0) {
        LOG_ERR("inode: read block %u failed for inode %u: %d", block, ino, rc);
        free(blk_buf);
        return rc;
    }

    copy_len = MIN((size_t)fs->inode_size, sizeof(tmp));
    if ((size_t)offset_in_block + copy_len > (size_t)fs->block_size) {
        LOG_ERR("inode: offset %u + size %zu exceeds block size %u",
                offset_in_block, copy_len, fs->block_size);
        free(blk_buf);
        return -EIO;
    }

    memset(&tmp, 0, sizeof(tmp));
    memcpy(&tmp, blk_buf + offset_in_block, copy_len);
    free(blk_buf);

    if (fs->has_csum) {
        if (!csum_inode_verify(fs->fs_seed, ino, &tmp)) {
            LOG_ERR("inode: checksum mismatch for inode %u", ino);
            return -EIO;
        }
    }

    *out = tmp;
    return 0;
}

uint64_t inode_size(const struct ext4_inode *inode)
{
    uint32_t lo = le32(inode->i_size_lo);
    uint32_t hi = le32(inode->i_size_high);

    if (inode_is_dir(inode)) {
        return (uint64_t)lo;
    }

    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

bool inode_is_dir(const struct ext4_inode *inode)
{
    return (le16(inode->i_mode) & EXT4_S_IFMT) == EXT4_S_IFDIR;
}

bool inode_is_reg(const struct ext4_inode *inode)
{
    return (le16(inode->i_mode) & EXT4_S_IFMT) == EXT4_S_IFREG;
}

bool inode_is_symlink(const struct ext4_inode *inode)
{
    return (le16(inode->i_mode) & EXT4_S_IFMT) == EXT4_S_IFLNK;
}

bool inode_uses_extents(const struct ext4_inode *inode)
{
    return (le32(inode->i_flags) & EXT4_EXTENTS_FL) != 0u;
}
