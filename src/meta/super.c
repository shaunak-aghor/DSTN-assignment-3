#include "bitmap.h"
#include "super.h"
#include "bcache.h"
#include "blockdev.h"
#include "byteorder.h"
#include "csum.h"
#include "fs.h"
#include "inode.h"
#include "log.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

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

static int sb_load_copy(struct fs *fs, const struct ext4_super_block *copy)
{
    struct ext4_super_block sb = *copy;
    uint32_t block_size = 0;
    uint32_t inode_size = 0;
    uint32_t n_groups = 0;
    uint32_t incompat = 0;
    uint32_t ro_compat = 0;
    bool readonly = fs->readonly;
    bool has_csum = false;
    uint32_t fs_seed = 0;
    int rc = 0;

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

int sb_load(struct fs *fs)
{
    struct ext4_super_block sb;
    int rc = bdev_read_bytes(&fs->dev, 1024u, sizeof(sb), &sb);

    if (rc < 0) {
        LOG_ERR("superblock: read at 1024 failed: %d", rc);
        return rc;
    }

    return sb_load_copy(fs, &sb);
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

static int sb_recompute_free_counts(struct fs *fs)
{
    uint8_t *block_bitmap = NULL;
    uint8_t *inode_bitmap = NULL;
    uint64_t free_blocks = 0;
    uint64_t free_inodes = 0;
    uint32_t inodes_per_group = le32(fs->sb.s_inodes_per_group);
    uint32_t total_inodes = le32(fs->sb.s_inodes_count);
    uint32_t g = 0;
    int rc = 0;

    block_bitmap = malloc(fs->block_size);
    inode_bitmap = malloc(fs->block_size);
    if (block_bitmap == NULL || inode_bitmap == NULL) {
        free(block_bitmap);
        free(inode_bitmap);
        return -ENOMEM;
    }

    for (g = 0; g < fs->n_groups; g++) {
        uint32_t group_blocks = group_block_count(fs, g);
        uint64_t first_inode = (uint64_t)g * inodes_per_group;
        uint32_t group_inodes = 0;
        uint32_t group_free_blocks = 0;
        uint32_t group_free_inodes = 0;
        uint32_t bit = 0;

        if (first_inode < total_inodes) {
            uint32_t remaining_inodes = total_inodes - (uint32_t)first_inode;
            group_inodes = remaining_inodes < inodes_per_group ?
                           remaining_inodes : inodes_per_group;
        }

        rc = bmp_load_block(fs, g, block_bitmap);
        if (rc < 0) {
            LOG_ERR("superblock restore: cannot read block bitmap for group %u: %d", g, rc);
            free(block_bitmap);
            free(inode_bitmap);
            return rc;
        }
        rc = bmp_load_inode(fs, g, inode_bitmap);
        if (rc < 0) {
            LOG_ERR("superblock restore: cannot read inode bitmap for group %u: %d", g, rc);
            free(block_bitmap);
            free(inode_bitmap);
            return rc;
        }

        for (bit = 0; bit < group_blocks; bit++) {
            if (!bmp_test(block_bitmap, bit)) {
                group_free_blocks++;
            }
        }
        for (bit = 0; bit < group_inodes; bit++) {
            if (!bmp_test(inode_bitmap, bit)) {
                group_free_inodes++;
            }
        }

        if (group_free_blocks > UINT16_MAX || group_free_inodes > UINT16_MAX) {
            free(block_bitmap);
            free(inode_bitmap);
            return -EIO;
        }

        set_le16(&fs->gd[g].bg_free_blocks_count_lo, (uint16_t)group_free_blocks);
        set_le16(&fs->gd[g].bg_free_inodes_count_lo, (uint16_t)group_free_inodes);
        free_blocks += group_free_blocks;
        free_inodes += group_free_inodes;
    }

    free(block_bitmap);
    free(inode_bitmap);

    if (free_inodes > UINT32_MAX) {
        return -EIO;
    }
    sb_set_free_blocks_count(&fs->sb, free_blocks);
    set_le32(&fs->sb.s_free_inodes_count, (uint32_t)free_inodes);
    return 0;
}

/* True if every byte of the block is 0 (a bitmap block that was never written). */
static bool block_all_zero(const uint8_t *block, uint32_t size)
{
    uint32_t i = 0;

    for (i = 0; i < size; i++) {
        if (block[i] != 0u) {
            return false;
        }
    }
    return true;
}

/*
 * Read one bitmap as it is on disk. A backup descriptor has the flags of mkfs, so
 * a written bitmap is used as it is and its UNINIT flag is cleared; an all-zero one
 * with UNINIT set was never initialized and is built by bmp_load_*.
 */
static int read_bitmap_raw(struct fs *fs, uint32_t g, bool inodes, uint8_t *bitmap)
{
    struct ext4_group_desc *gd = &fs->gd[g];
    uint16_t flags = le16(gd->bg_flags);
    uint16_t uninit = EXT4_BG_BLOCK_UNINIT;
    uint32_t blk = gd_block_bitmap(fs, g);
    int rc = 0;

    if (inodes) {
        uninit = EXT4_BG_INODE_UNINIT;
        blk = gd_inode_bitmap(fs, g);
    }
    rc = bdev_read(&fs->dev, blk, bitmap);
    if (rc < 0) {
        return rc;
    }
    if (block_all_zero(bitmap, fs->block_size) && (flags & uninit) != 0u) {
        if (inodes) {
            return bmp_load_inode(fs, g, bitmap);
        }
        return bmp_load_block(fs, g, bitmap);
    }
    set_le16(&gd->bg_flags, (uint16_t)(flags & ~uninit));
    return 0;
}

/*
 * The descriptors came from a backup (written by mkfs, so old): rebuild every
 * group's flags, directory count, unused inodes and bitmap checksums from the disk.
 */
static int rebuild_groups_from_disk(struct fs *fs)
{
    uint32_t inodes_per_group = le32(fs->sb.s_inodes_per_group);
    uint32_t block_bytes = le32(fs->sb.s_blocks_per_group) / 8u;
    uint32_t inode_bytes = inodes_per_group / 8u;
    uint8_t *blocks = malloc(fs->block_size);
    uint8_t *inodes = malloc(fs->block_size);
    uint32_t g = 0;
    int rc = 0;

    if (blocks == NULL || inodes == NULL) {
        free(blocks);
        free(inodes);
        return -ENOMEM;
    }
    for (g = 0; g < fs->n_groups && rc == 0; g++) {
        struct ext4_group_desc *gd = &fs->gd[g];
        uint32_t dirs = 0;
        uint32_t last_used = 0;
        bool any_used = false;
        uint32_t bit = 0;

        rc = read_bitmap_raw(fs, g, false, blocks);
        if (rc == 0) {
            rc = read_bitmap_raw(fs, g, true, inodes);
        }
        for (bit = 0; rc == 0 && bit < inodes_per_group; bit++) {
            struct ext4_inode inode;
            uint32_t ino = g * inodes_per_group + bit + 1u;

            if (!bmp_test(inodes, bit)) {
                continue;
            }
            any_used = true;
            last_used = bit;
            if (inode_read(fs, ino, &inode) == 0 && inode_is_dir(&inode)) {
                dirs++;
            }
        }
        if (rc < 0) {
            break;
        }
        set_le16(&gd->bg_used_dirs_count_lo, (uint16_t)dirs);
        if (any_used) {
            set_le16(&gd->bg_itable_unused_lo, (uint16_t)(inodes_per_group - last_used - 1u));
        } else {
            set_le16(&gd->bg_itable_unused_lo, (uint16_t)inodes_per_group);
        }
        if (fs->has_csum) {
            csum_block_bitmap_set(fs->fs_seed, blocks, block_bytes, gd);
            csum_inode_bitmap_set(fs->fs_seed, inodes, inode_bytes, gd);
        }
    }
    free(blocks);
    free(inodes);
    return rc;
}

int sb_restore_from_backup(struct fs *fs)
{
    static const uint32_t block_sizes[] = {1024u, 2048u, 4096u};
    struct stat image_stat;
    uint64_t image_size = 0;
    size_t size_index = 0;
    int rc = 0;

    if (fs == NULL) {
        return -EINVAL;
    }
    if (fs->readonly || !fs->dev.writable) {
        return -EROFS;
    }
    if (fstat(fs->dev.fd, &image_stat) < 0) {
        return -errno;
    }
    if (image_stat.st_size < 0) {
        return -EIO;
    }
    image_size = (uint64_t)image_stat.st_size;

    for (size_index = 0; size_index < sizeof(block_sizes) / sizeof(block_sizes[0]);
         size_index++) {
        uint32_t block_size = block_sizes[size_index];
        uint32_t first_data = block_size == 1024u ? 1u : 0u;
        uint32_t bpg = block_size * 8u;

        /* Probe common power-of-two group sizes, including this project's 8192-block groups. */
        while (bpg >= 1024u) {
            uint64_t image_blocks = image_size / block_size;
            uint64_t remaining_blocks = 0;
            uint64_t group_limit = 0;
            uint64_t group = 0;

            if (image_blocks <= first_data) {
                break;
            }
            remaining_blocks = image_blocks - first_data;
            group_limit = (remaining_blocks + bpg - 1u) / bpg;

            for (group = 1u; group < group_limit; group++) {
                uint64_t group_start = (uint64_t)first_data + group * bpg;
                uint64_t backup_off = group_start * block_size;
                struct ext4_super_block backup;
                uint32_t feature_compat = 0;
                uint32_t feature_ro_compat = 0;
                uint32_t expected_log = 0;
                struct fs candidate_fs;
                bool candidate_readonly = false;

                if (group > UINT16_MAX) {
                    break;
                }
                if (!group_has_super((uint32_t)group)) {
                    continue;
                }
                if (backup_off > image_size ||
                    sizeof(backup) > image_size - backup_off) {
                    break;
                }
                rc = bdev_read_bytes(&fs->dev, backup_off, sizeof(backup), &backup);
                if (rc < 0) {
                    continue;
                }

                expected_log = block_size == 1024u ? 0u :
                               block_size == 2048u ? 1u : 2u;
                feature_compat = le32(backup.s_feature_compat);
                feature_ro_compat = le32(backup.s_feature_ro_compat);
                if (le16(backup.s_magic) != EXT4_SUPER_MAGIC ||
                    le32(backup.s_log_block_size) != expected_log ||
                    le16(backup.s_block_group_nr) != (uint16_t)group ||
                    le32(backup.s_first_data_block) != first_data ||
                    le32(backup.s_blocks_per_group) != bpg ||
                    (feature_ro_compat & EXT4_FEATURE_RO_COMPAT_SPARSE_SUPER) == 0u ||
                    (feature_compat & EXT4_FEATURE_COMPAT_SPARSE_SUPER2) != 0u) {
                    continue;
                }
                if ((feature_ro_compat & EXT4_FEATURE_RO_COMPAT_METADATA_CSUM) != 0u &&
                    !csum_sb_verify(&backup)) {
                    continue;
                }

                memset(&candidate_fs, 0, sizeof(candidate_fs));
                candidate_fs.dev = fs->dev;
                candidate_fs.readonly = false;
                rc = sb_load_copy(&candidate_fs, &backup);
                if (rc < 0) {
                    continue;
                }
                if (group >= candidate_fs.n_groups) {
                    continue;
                }

                /*
                 * The primary descriptors are newer than any backup (only mkfs,
                 * resize2fs and e2fsck write backups), so they are used when their
                 * checksums are right; otherwise the backup, rebuilt from the disk.
                 */
                rc = gdt_load(&candidate_fs);
                if (rc < 0) {
                    LOG_WARN("superblock restore: primary descriptors are damaged; "
                             "using the backup in group %llu", (unsigned long long)group);
                    rc = gdt_load_backup(&candidate_fs, (uint32_t)group);
                    if (rc == 0) {
                        rc = rebuild_groups_from_disk(&candidate_fs);
                    }
                }
                if (rc < 0) {
                    LOG_WARN("superblock restore: descriptors for group %llu are invalid: %d",
                             (unsigned long long)group, rc);
                    gdt_free(&candidate_fs);
                    continue;
                }
                rc = sb_recompute_free_counts(&candidate_fs);
                if (rc < 0) {
                    LOG_WARN("superblock restore: bitmaps for backup group %llu are invalid: %d",
                             (unsigned long long)group, rc);
                    gdt_free(&candidate_fs);
                    continue;
                }

                candidate_readonly = candidate_fs.readonly;
                set_le16(&candidate_fs.sb.s_block_group_nr, 0u);
                candidate_fs.readonly = false;
                rc = gdt_write_all(&candidate_fs);
                if (rc == 0) {
                    rc = sb_write(&candidate_fs);
                }
                if (rc == 0) {
                    rc = bdev_flush(&candidate_fs.dev);
                }
                if (rc < 0) {
                    gdt_free(&candidate_fs);
                    return rc;
                }

                free(fs->gd);
                fs->sb = candidate_fs.sb;
                fs->gd = candidate_fs.gd;
                candidate_fs.gd = NULL;
                fs->block_size = candidate_fs.block_size;
                fs->inode_size = candidate_fs.inode_size;
                fs->n_groups = candidate_fs.n_groups;
                fs->fs_seed = candidate_fs.fs_seed;
                fs->has_csum = candidate_fs.has_csum;
                fs->readonly = candidate_readonly;
                LOG_WARN("superblock restore: repaired primary copy from group %llu",
                         (unsigned long long)group);
                return 0;
            }

            bpg /= 2u;
        }
    }

    LOG_ERR("superblock restore: no valid backup superblock found");
    return -EIO;
}
