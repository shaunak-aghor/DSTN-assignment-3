#include "super.h"
#include "byteorder.h"
#include "check.h"
#include "csum.h"
#include "fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void build_valid_sb(struct ext4_super_block *sb)
{
    memset(sb, 0, sizeof(*sb));
    set_le16(&sb->s_magic, EXT4_SUPER_MAGIC);
    set_le32(&sb->s_log_block_size, 2u);
    set_le32(&sb->s_blocks_per_group, 8192u);
    set_le32(&sb->s_inodes_per_group, 8192u);
    set_le32(&sb->s_blocks_count_lo, 32768u);
    set_le16(&sb->s_inode_size, 256u);
    set_le32(&sb->s_feature_incompat, EXT4_SUPPORTED_INCOMPAT);
    set_le32(&sb->s_feature_ro_compat, EXT4_SUPPORTED_RO_COMPAT);
    sb->s_uuid[0] = 0xABu;
    sb->s_checksum_type = EXT4_CRC32C_CHKSUM;
    csum_sb_set(sb);
}

static void write_temp_sb_image(const struct ext4_super_block *sb, char *path_out)
{
    int fd = -1;
    uint8_t zeros[2048];

    strcpy(path_out, "/tmp/test_super_XXXXXX");
    fd = mkstemp(path_out);
    CHECK(fd >= 0);

    memset(zeros, 0, sizeof(zeros));
    CHECK_EQ(write(fd, zeros, sizeof(zeros)), (ssize_t)sizeof(zeros));
    CHECK_EQ(lseek(fd, 1024, SEEK_SET), (off_t)1024);
    CHECK_EQ(write(fd, sb, sizeof(*sb)), (ssize_t)sizeof(*sb));
    close(fd);
}

static void test_sb_validation_cases(void)
{
    struct ext4_super_block sb;
    struct fs fs;
    char path[64];

    /* Valid superblock loads cleanly. */
    build_valid_sb(&sb);
    write_temp_sb_image(&sb, path);
    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, path, false), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK_EQ(fs.block_size, 4096u);
    CHECK_EQ(fs.inode_size, 256u);
    CHECK_EQ(fs.n_groups, 4u);
    CHECK(!fs.readonly);
    bdev_close(&fs.dev);
    unlink(path);

    /* Bad magic is refused. */
    build_valid_sb(&sb);
    set_le16(&sb.s_magic, 0x1234u);
    csum_sb_set(&sb);
    write_temp_sb_image(&sb, path);
    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, path, false), 0);
    CHECK_EQ(sb_load(&fs), -EINVAL);
    bdev_close(&fs.dev);
    unlink(path);

    /* Unknown incompat bit is refused. */
    build_valid_sb(&sb);
    set_le32(&sb.s_feature_incompat, EXT4_FEATURE_INCOMPAT_64BIT);
    csum_sb_set(&sb);
    write_temp_sb_image(&sb, path);
    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, path, false), 0);
    CHECK_EQ(sb_load(&fs), -ENOTSUP);
    bdev_close(&fs.dev);
    unlink(path);

    /* Unknown ro_compat bit forces read-only. */
    build_valid_sb(&sb);
    set_le32(&sb.s_feature_ro_compat,
             EXT4_SUPPORTED_RO_COMPAT | EXT4_FEATURE_RO_COMPAT_PROJECT);
    csum_sb_set(&sb);
    write_temp_sb_image(&sb, path);
    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, path, false), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK(fs.readonly);
    bdev_close(&fs.dev);
    unlink(path);

    /* Block sizes other than 4096 are refused (the block layer uses 4096). */
    build_valid_sb(&sb);
    set_le32(&sb.s_log_block_size, 0u);
    set_le32(&sb.s_first_data_block, 1u);
    csum_sb_set(&sb);
    write_temp_sb_image(&sb, path);
    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, path, false), 0);
    CHECK_EQ(sb_load(&fs), -EINVAL);
    bdev_close(&fs.dev);
    unlink(path);

    /* Inode sizes other than 256 are refused. */
    build_valid_sb(&sb);
    set_le16(&sb.s_inode_size, 512u);
    csum_sb_set(&sb);
    write_temp_sb_image(&sb, path);
    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, path, false), 0);
    CHECK_EQ(sb_load(&fs), -EINVAL);
    bdev_close(&fs.dev);
    unlink(path);

    /* A checksum type other than CRC32C is refused. */
    build_valid_sb(&sb);
    sb.s_checksum_type = 0u;
    csum_sb_set(&sb);
    write_temp_sb_image(&sb, path);
    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, path, false), 0);
    CHECK_EQ(sb_load(&fs), -ENOTSUP);
    bdev_close(&fs.dev);
    unlink(path);

    /* A block count above 2^32 needs the 64bit feature, which is not supported. */
    build_valid_sb(&sb);
    set_le32(&sb.s_blocks_count_lo, 0u);
    set_le32(&sb.s_blocks_count_hi, 0x2000u);
    csum_sb_set(&sb);
    write_temp_sb_image(&sb, path);
    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, path, false), 0);
    CHECK_EQ(sb_load(&fs), -EINVAL);
    bdev_close(&fs.dev);
    unlink(path);

    /* Bad checksum is refused with -EIO. */
    build_valid_sb(&sb);
    sb.s_uuid[1] ^= 0xFFu;
    write_temp_sb_image(&sb, path);
    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, path, false), 0);
    CHECK_EQ(sb_load(&fs), -EIO);
    bdev_close(&fs.dev);
    unlink(path);
}

static void test_sb_block_counts(void)
{
    struct ext4_super_block sb;
    uint64_t big = 0x0000000123456789ull;

    memset(&sb, 0, sizeof(sb));
    set_le32(&sb.s_free_blocks_count_lo, 0x89ABCDEFu);
    set_le32(&sb.s_free_blocks_count_hi, 0x1u);
    set_le32(&sb.s_r_blocks_count_lo, 0x100u);
    set_le32(&sb.s_r_blocks_count_hi, 0x2u);
    CHECK(sb_free_blocks_count(&sb) == 0x189ABCDEFull);
    CHECK(sb_r_blocks_count(&sb) == 0x200000100ull);

    sb_set_free_blocks_count(&sb, big);
    CHECK(sb_free_blocks_count(&sb) == big);
    CHECK_EQ_U32(le32(sb.s_free_blocks_count_lo), 0x23456789u);
    CHECK_EQ_U32(le32(sb.s_free_blocks_count_hi), 0x1u);
}

static void test_sb_base_image(void)
{
    struct fs fs;

    /* make test creates the images first; a missing image is a failure. */
    CHECK(access("tests/images/base.img", F_OK) == 0);
    if (access("tests/images/base.img", F_OK) != 0) {
        return;
    }

    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, "tests/images/base.img", false), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK_EQ(fs.block_size, 4096u);
    CHECK_EQ(fs.inode_size, 256u);
    CHECK_EQ(fs.n_groups, 4u);
    CHECK_EQ(sb_blocks_count(&fs.sb), (uint64_t)32768u);
    CHECK(!fs.readonly);
    CHECK(fs.has_csum);
    bdev_close(&fs.dev);
}

/* An image without sparse_super keeps backups in every group: it is only read. */
static void test_sb_non_sparse_is_readonly(void)
{
    char path[64];
    char cmd[512];
    struct fs fs;
    int fd = -1;

    strcpy(path, "/tmp/test_super_ns_XXXXXX");
    fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    close(fd);
    snprintf(cmd, sizeof(cmd),
             "PATH=$PATH:/usr/sbin:/sbin; rm -f %s && truncate -s 64M %s && "
             "mkfs.ext4 -q -F -b 4096 -I 256 -g 8192 "
             "-O ^sparse_super,^dir_index,^flex_bg,^64bit,^resize_inode,^ext_attr,"
             "^orphan_file,^inline_data,^fast_commit,^metadata_csum_seed %s",
             path, path, path);
    CHECK_EQ(system(cmd), 0);

    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, path, true), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK(fs.readonly);
    bdev_close(&fs.dev);
    unlink(path);
}

static int copy_image_file(const char *source_path, const char *destination_path)
{
    uint8_t buffer[65536];
    FILE *source = fopen(source_path, "rb");
    FILE *destination = NULL;
    size_t bytes_read = 0;
    int result = 0;

    if (source == NULL) {
        return -1;
    }
    destination = fopen(destination_path, "wb");
    if (destination == NULL) {
        fclose(source);
        return -1;
    }

    while ((bytes_read = fread(buffer, 1, sizeof(buffer), source)) > 0) {
        if (fwrite(buffer, 1, bytes_read, destination) != bytes_read) {
            result = -1;
            break;
        }
    }
    if (ferror(source)) {
        result = -1;
    }
    if (fclose(source) != 0) {
        result = -1;
    }
    if (fclose(destination) != 0) {
        result = -1;
    }
    return result;
}

static void test_sb_restore_from_backup(void)
{
    char path[] = "/tmp/test_super_restore_XXXXXX";
    char cmd[256];
    uint8_t zeros[1024] = {0};
    struct fs fs;
    FILE *image = NULL;
    uint64_t free_blocks = 0;
    uint64_t free_inodes = 0;
    uint32_t group = 0;
    int fd = -1;
    int rc = 0;

    fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    CHECK_EQ(close(fd), 0);
    CHECK_EQ(copy_image_file("tests/images/base.img", path), 0);

    image = fopen(path, "r+b");
    CHECK(image != NULL);
    if (image == NULL) {
        unlink(path);
        return;
    }
    CHECK_EQ(fseek(image, 1024L, SEEK_SET), 0);
    CHECK_EQ(fwrite(zeros, 1, sizeof(zeros), image), sizeof(zeros));
    CHECK_EQ(fclose(image), 0);

    memset(&fs, 0, sizeof(fs));
    rc = fs_mount(&fs, path, true);
    CHECK_EQ(rc, 0);
    if (rc == 0) {
        CHECK_EQ(le16(fs.sb.s_magic), (uint16_t)EXT4_SUPER_MAGIC);
        CHECK_EQ(le16(fs.sb.s_block_group_nr), (uint16_t)0);
        CHECK(fs.readonly);
        for (group = 0; group < fs.n_groups; group++) {
            free_blocks += le16(fs.gd[group].bg_free_blocks_count_lo);
            free_inodes += le16(fs.gd[group].bg_free_inodes_count_lo);
        }
        CHECK(sb_free_blocks_count(&fs.sb) == free_blocks);
        CHECK(le32(fs.sb.s_free_inodes_count) == free_inodes);
        fs_unmount(&fs);
    }
    snprintf(cmd, sizeof(cmd), "e2fsck -fn '%s' >/dev/null 2>&1", path);
    CHECK_EQ(system(cmd), 0);
    CHECK_EQ(unlink(path), 0);
}

int main(void)
{
    RUN_TEST(test_sb_validation_cases);
    RUN_TEST(test_sb_block_counts);
    RUN_TEST(test_sb_base_image);
    RUN_TEST(test_sb_non_sparse_is_readonly);
    RUN_TEST(test_sb_restore_from_backup);
    TEST_SUMMARY();
}
