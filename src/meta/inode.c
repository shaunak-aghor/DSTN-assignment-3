#include "inode.h"
#include "blockdev.h"
#include "byteorder.h"
#include "csum.h"
#include "fs.h"
#include "log.h"
#include "super.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EXT4_S_IFMT  0xF000u
#define EXT4_S_IFDIR 0x4000u
#define EXT4_S_IFREG 0x8000u
#define EXT4_S_IFLNK 0xA000u

/*
 * Find where inode ino is stored (presentation 1.1, "Locating inode n on disk").
 * block: block of the inode table that holds it. offset: byte offset in that block.
 * Returns 0, or -EINVAL for an invalid inode number, -EIO for a missing table.
 */
static int inode_locate(struct fs *fs, uint32_t ino, uint32_t *block, uint32_t *offset)
{
    uint32_t inodes_count = le32(fs->sb.s_inodes_count);
    uint32_t inodes_per_group = le32(fs->sb.s_inodes_per_group);
    uint32_t index_total = 0;
    uint32_t group = 0;
    uint32_t index = 0;
    uint32_t byte_offset = 0;
    uint32_t table_start = 0;
    uint64_t block64 = 0;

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

    /* Computed in 64 bits; gdt_load checked that the table lies inside the file system. */
    block64 = (uint64_t)table_start + byte_offset / fs->block_size;
    if (block64 >= sb_blocks_count(&fs->sb) || block64 > UINT32_MAX) {
        LOG_ERR("inode: table block %llu of inode %u is outside the file system",
                (unsigned long long)block64, ino);
        return -EIO;
    }
    *block = (uint32_t)block64;
    *offset = byte_offset % fs->block_size;
    return 0;
}

int inode_read(struct fs *fs, uint32_t ino, struct ext4_inode *out)
{
    uint32_t block = 0;
    uint32_t offset_in_block = 0;
    uint8_t *blk_buf = NULL;
    struct ext4_inode tmp;
    size_t copy_len = 0;
    int rc = 0;

    rc = inode_locate(fs, ino, &block, &offset_in_block);
    if (rc < 0) {
        return rc;
    }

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

int inode_write(struct fs *fs, uint32_t ino, const struct ext4_inode *in)
{
    uint32_t block = 0;
    uint32_t offset_in_block = 0;
    uint8_t *blk_buf = NULL;
    struct ext4_inode tmp;
    int rc = 0;

    if (fs->readonly) {
        return -EROFS;
    }

    rc = inode_locate(fs, ino, &block, &offset_in_block);
    if (rc < 0) {
        return rc;
    }

    /* Compute the checksum on a copy, so the caller's inode is not changed. */
    tmp = *in;
    if (fs->has_csum) {
        csum_inode_set(fs->fs_seed, ino, &tmp);
    }

    blk_buf = malloc(fs->block_size);
    if (blk_buf == NULL) {
        return -ENOMEM;
    }

    /* One 4 KiB block holds 16 inodes: read it, replace this inode, write it (1.1). */
    rc = bdev_read(&fs->dev, block, blk_buf);
    if (rc < 0) {
        LOG_ERR("inode: read block %u failed for inode %u: %d", block, ino, rc);
        free(blk_buf);
        return rc;
    }
    memcpy(blk_buf + offset_in_block, &tmp, sizeof(tmp));
    rc = bdev_write(&fs->dev, block, blk_buf);
    free(blk_buf);
    if (rc < 0) {
        LOG_ERR("inode: write block %u failed for inode %u: %d", block, ino, rc);
        return rc;
    }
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

void inode_init_new(struct ext4_inode *inode, uint16_t mode, uint32_t uid, uint32_t gid,
                    uint16_t links)
{
    uint32_t now = (uint32_t)time(NULL);

    memset(inode, 0, sizeof(*inode));
    set_le16(&inode->i_mode, mode);
    set_le16(&inode->i_uid, (uint16_t)(uid & 0xFFFFu));
    set_le16(&inode->l_i_uid_high, (uint16_t)(uid >> 16));
    set_le16(&inode->i_gid, (uint16_t)(gid & 0xFFFFu));
    set_le16(&inode->l_i_gid_high, (uint16_t)(gid >> 16));
    set_le32(&inode->i_atime, now);
    set_le32(&inode->i_ctime, now);
    set_le32(&inode->i_mtime, now);
    set_le32(&inode->i_crtime, now);
    set_le16(&inode->i_links_count, links);
    set_le16(&inode->i_extra_isize, 32u);
}

void inode_add_blocks(const struct fs *fs, struct ext4_inode *inode, int64_t count)
{
    uint64_t lo = le32(inode->i_blocks_lo);
    uint64_t hi = le16(inode->l_i_blocks_high);
    uint64_t sectors = (hi << 32) | lo;
    int64_t per_block = (int64_t)(fs->block_size / 512u);

    /* With the huge_file flag, i_blocks counts file system blocks (1 per block). */
    if ((le32(inode->i_flags) & EXT4_HUGE_FILE_FL) != 0u) {
        per_block = 1;
    }

    sectors = (uint64_t)((int64_t)sectors + count * per_block);
    set_le32(&inode->i_blocks_lo, (uint32_t)(sectors & 0xFFFFFFFFu));
    set_le16(&inode->l_i_blocks_high, (uint16_t)((sectors >> 32) & 0xFFFFu));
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
