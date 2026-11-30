#include "super.h"
#include "bcache.h"
#include "blockdev.h"
#include "byteorder.h"
#include "csum.h"
#include "fs.h"
#include "log.h"

#include <string.h>

static uint64_t combine_lo_hi(uint32_t lo, uint32_t hi)
{
    uint64_t hi64 = (uint64_t)hi;
    uint64_t lo64 = (uint64_t)lo;

    return (hi64 << 32) | lo64;
}

uint64_t sb_blocks_count(const struct ext4_super_block *sb)
{
    uint32_t lo = le32(sb->s_blocks_count_lo);
    uint32_t hi = le32(sb->s_blocks_count_hi);

    return combine_lo_hi(lo, hi);
}

uint64_t sb_free_blocks_count(const struct ext4_super_block *sb)
{
    uint32_t lo = le32(sb->s_free_blocks_count_lo);
    uint32_t hi = le32(sb->s_free_blocks_count_hi);

    return combine_lo_hi(lo, hi);
}

uint64_t sb_r_blocks_count(const struct ext4_super_block *sb)
{
    uint32_t lo = le32(sb->s_r_blocks_count_lo);
    uint32_t hi = le32(sb->s_r_blocks_count_hi);

    return combine_lo_hi(lo, hi);
}

void sb_set_free_blocks_count(struct ext4_super_block *sb, uint64_t count)
{
    uint32_t lo = (uint32_t)(count & 0xFFFFFFFFu);
    uint32_t hi = (uint32_t)((count >> 32) & 0xFFFFFFFFu);

    set_le32(&sb->s_free_blocks_count_lo, lo);
    set_le32(&sb->s_free_blocks_count_hi, hi);
}

static bool is_power_of_two(uint32_t val)
{
    if (val == 0u) {
        return false;
    }

    return (val & (val - 1u)) == 0u;
}

static int sb_validate_geometry(const struct ext4_super_block *sb, uint32_t *out_block_size,
                                uint32_t *out_inode_size, uint32_t *out_n_groups)
{
    uint32_t log_bs = le32(sb->s_log_block_size);
    uint32_t block_size = 0;
    uint32_t bpg = 0;
    uint32_t ipg = 0;
    uint32_t isz = 0;
    uint64_t blocks_count = 0;
    uint32_t first_data = 0;
    uint64_t data_blocks = 0;
    uint64_t n_groups = 0;

    if (log_bs > 6u) {
        LOG_ERR("superblock: bad s_log_block_size %u", log_bs);
        return -EINVAL;
    }

    block_size = 1024u << log_bs;

    /* The block layer reads and writes fixed 4096-byte blocks (B = 4096, conventions). */
    if (block_size != BDEV_BLOCK_SIZE) {
        LOG_ERR("superblock: block size %u is not supported (only %u)",
                block_size, BDEV_BLOCK_SIZE);
        return -EINVAL;
    }

    bpg = le32(sb->s_blocks_per_group);
    ipg = le32(sb->s_inodes_per_group);
    if (bpg == 0u || bpg > 8u * block_size) {
        LOG_ERR("superblock: bad s_blocks_per_group %u", bpg);
        return -EINVAL;
    }
    if (ipg == 0u || ipg > 8u * block_size) {
        LOG_ERR("superblock: bad s_inodes_per_group %u", ipg);
        return -EINVAL;
    }

    isz = le16(sb->s_inode_size);
    if (isz < 128u || !is_power_of_two(isz) || isz > block_size) {
        LOG_ERR("superblock: bad s_inode_size %u", isz);
        return -EINVAL;
    }

    /* struct ext4_inode and its checksum cover exactly 256 bytes (1.1). */
    if (isz != (uint32_t)sizeof(struct ext4_inode)) {
        LOG_ERR("superblock: inode size %u is not supported (only %zu)",
                isz, sizeof(struct ext4_inode));
        return -EINVAL;
    }

    blocks_count = sb_blocks_count(sb);
    first_data = le32(sb->s_first_data_block);
    if (block_size == 1024u && first_data == 0u) {
        LOG_ERR("superblock: s_first_data_block must be >= 1 for 1024-byte blocks");
        return -EINVAL;
    }
    /* Without the 64bit feature block numbers are 32 bits (Feature set: ^64bit). */
    if (blocks_count > UINT32_MAX) {
        LOG_ERR("superblock: %llu blocks need 64-bit block numbers",
                (unsigned long long)blocks_count);
        return -EINVAL;
    }
    if (blocks_count <= first_data) {
        LOG_ERR("superblock: bad blocks_count=%llu first_data=%u",
                (unsigned long long)blocks_count, first_data);
        return -EINVAL;
    }

    /* Number of groups, rounded up; computed in 64 bits so it cannot overflow. */
    data_blocks = blocks_count - (uint64_t)first_data;
    n_groups = data_blocks / (uint64_t)bpg;
    if (data_blocks % (uint64_t)bpg != 0u) {
        n_groups = n_groups + 1u;
    }
    if (n_groups > UINT32_MAX) {
        LOG_ERR("superblock: too many groups (%llu)", (unsigned long long)n_groups);
        return -EINVAL;
    }

    *out_block_size = block_size;
    *out_inode_size = isz;
    *out_n_groups = (uint32_t)n_groups;
    return 0;
}

int sb_load(struct fs *fs)
{
    struct ext4_super_block sb;
    uint32_t block_size = 0;
    uint32_t inode_size = 0;
    uint32_t n_groups = 0;
    uint32_t incompat = 0;
    uint32_t ro_compat = 0;
    bool readonly = fs->readonly;
    bool has_csum = false;
    uint32_t fs_seed = 0;
    int rc = 0;

    rc = bdev_read_bytes(&fs->dev, 1024u, sizeof(sb), &sb);
    if (rc < 0) {
        LOG_ERR("superblock: read at 1024 failed: %d", rc);
        return rc;
    }

    if (le16(sb.s_magic) != EXT4_SUPER_MAGIC) {
        LOG_ERR("superblock: bad magic 0x%04x", le16(sb.s_magic));
        return -EINVAL;
    }

    rc = sb_validate_geometry(&sb, &block_size, &inode_size, &n_groups);
    if (rc < 0) {
        return rc;
    }

    incompat = le32(sb.s_feature_incompat);
    if ((incompat & ~EXT4_SUPPORTED_INCOMPAT) != 0u) {
        LOG_ERR("superblock: unsupported incompat flags 0x%08x",
                incompat & ~EXT4_SUPPORTED_INCOMPAT);
        return -ENOTSUP;
    }

    ro_compat = le32(sb.s_feature_ro_compat);
    if ((ro_compat & ~EXT4_SUPPORTED_RO_COMPAT) != 0u) {
        LOG_WARN("superblock: unknown ro_compat flags 0x%08x, mounting read-only",
                 ro_compat & ~EXT4_SUPPORTED_RO_COMPAT);
        readonly = true;
    }

    /*
     * Writing assumes the sparse_super backup layout (groups 0, 1 and powers of
     * 3, 5, 7; presentation 2.1). Without it, or with sparse_super2, other groups
     * hold backups, so such an image is only read.
     */
    if ((ro_compat & EXT4_FEATURE_RO_COMPAT_SPARSE_SUPER) == 0u ||
        (le32(sb.s_feature_compat) & EXT4_FEATURE_COMPAT_SPARSE_SUPER2) != 0u) {
        LOG_WARN("superblock: backup layout is not sparse_super, mounting read-only");
        readonly = true;
    }

    has_csum = (ro_compat & EXT4_FEATURE_RO_COMPAT_METADATA_CSUM) != 0u;
    if (has_csum) {
        if (sb.s_checksum_type != EXT4_CRC32C_CHKSUM) {
            LOG_ERR("superblock: unsupported checksum type %u", sb.s_checksum_type);
            return -ENOTSUP;
        }
        if (!csum_sb_verify(&sb)) {
            LOG_ERR("superblock: checksum mismatch");
            return -EIO;
        }
        fs_seed = csum_fs_seed(sb.s_uuid);
    }

    fs->sb = sb;
    fs->block_size = block_size;
    fs->inode_size = inode_size;
    fs->n_groups = n_groups;
    fs->readonly = readonly;
    fs->has_csum = has_csum;
    fs->fs_seed = fs_seed;
    return 0;
}

int sb_write(struct fs *fs)
{
    uint8_t block[BDEV_BLOCK_SIZE];
    uint64_t sb_off = 1024u;
    uint64_t blk = sb_off / fs->block_size;
    size_t off_in_block = (size_t)(sb_off % fs->block_size);
    int rc = 0;

    if (fs->readonly) {
        return -EROFS;
    }
    if (fs->has_csum) {
        csum_sb_set(&fs->sb);
    }

    /* The superblock shares block 0 with the boot area: read, patch, write. */
    rc = bc_read(fs, blk, block);
    if (rc < 0) {
        LOG_ERR("superblock: read of block %llu failed: %d", (unsigned long long)blk, rc);
        return rc;
    }
    memcpy(block + off_in_block, &fs->sb, sizeof(fs->sb));
    rc = bc_write(fs, blk, block);
    if (rc < 0) {
        LOG_ERR("superblock: write of block %llu failed: %d", (unsigned long long)blk, rc);
        return rc;
    }
    return 0;
}
