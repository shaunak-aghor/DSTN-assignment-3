#include "backup.h"
#include "bitmap.h"
#include "blockdev.h"
#include "byteorder.h"
#include "check.h"
#include "extent.h"
#include "fs.h"
#include "inode.h"
#include "jbd2_disk.h"
#include "super.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void verify_used_blocks_equal(struct fs *orig, struct fs *restored)
{
    uint8_t bmp[4096];
    uint8_t b1[4096];
    uint8_t b2[4096];
    uint32_t g = 0;

    CHECK_EQ(orig->n_groups, restored->n_groups);
    for (g = 0u; g < orig->n_groups; g++) {
        uint32_t first = group_first_block(orig, g);
        uint32_t count = group_block_count(orig, g);
        uint32_t i = 0;

        CHECK_EQ(bmp_load_block(orig, g, bmp), 0);
        for (i = 0u; i < count; i++) {
            uint64_t blk = (uint64_t)first + (uint64_t)i;

            if (!bmp_test(bmp, i)) {
                continue;
            }
            CHECK_EQ(bdev_read(&orig->dev, blk, b1), 0);
            CHECK_EQ(bdev_read(&restored->dev, blk, b2), 0);
            CHECK_EQ(memcmp(b1, b2, sizeof(b1)), 0);
        }
    }
}

static void test_backup_save_restore(void)
{
    struct fs orig;
    struct fs restored;
    struct stat bkp_st;
    struct stat img_st;
    char bkp_path[64];
    char out_img[64];
    int fd = -1;
    uint8_t flip = 0;

    if (access("tests/images/base.img", F_OK) != 0) {
        return;
    }

    strcpy(bkp_path, "/tmp/test_bkp_XXXXXX");
    fd = mkstemp(bkp_path);
    CHECK(fd >= 0);
    if (fd >= 0) {
        close(fd);
    }

    strcpy(out_img, "/tmp/test_bkp_img_XXXXXX");
    fd = mkstemp(out_img);
    CHECK(fd >= 0);
    if (fd >= 0) {
        close(fd);
    }

    CHECK_EQ(fs_mount(&orig, "tests/images/base.img", true), 0);
    CHECK_EQ(backup_save(&orig, bkp_path), 0);

    CHECK_EQ(stat("tests/images/base.img", &img_st), 0);
    CHECK_EQ(stat(bkp_path, &bkp_st), 0);
    CHECK(bkp_st.st_size < img_st.st_size / 2);

    CHECK_EQ(backup_restore(bkp_path, out_img), 0);
    CHECK_EQ(fs_mount(&restored, out_img, true), 0);
    verify_used_blocks_equal(&orig, &restored);
    fs_unmount(&restored);
    fs_unmount(&orig);

    /* Corrupting one byte of the backup makes restore fail with -EIO. */
    fd = open(bkp_path, O_RDWR);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK_EQ(pread(fd, &flip, 1, 100), (ssize_t)1);
        flip ^= 0x01u;
        CHECK_EQ(pwrite(fd, &flip, 1, 100), (ssize_t)1);
        close(fd);
    }
    CHECK_EQ(backup_restore(bkp_path, out_img), -EIO);

    unlink(bkp_path);
    unlink(out_img);
}

static void test_backup_refuses_nonempty_journal(void)
{
    char tmp_img[64];
    char bkp_path[64];
    char cmd[256];
    struct fs fs;
    struct ext4_inode jnl_ino;
    uint64_t pblk = 0;
    uint32_t ext_len = 0;
    uint8_t blk[4096];
    journal_superblock_t *jsb = NULL;
    int fd = -1;

    if (access("tests/images/small.img", F_OK) != 0) {
        return;
    }

    strcpy(tmp_img, "/tmp/test_bkp_jnl_XXXXXX");
    fd = mkstemp(tmp_img);
    CHECK(fd >= 0);
    if (fd >= 0) {
        close(fd);
    }
    strcpy(bkp_path, "/tmp/test_bkp_jnl_out_XXXXXX");
    fd = mkstemp(bkp_path);
    CHECK(fd >= 0);
    if (fd >= 0) {
        close(fd);
    }

    snprintf(cmd, sizeof(cmd), "cp tests/images/small.img %s", tmp_img);
    CHECK_EQ(system(cmd), 0);

    /* Mark journal superblock s_start = 1 (non-empty). */
    CHECK_EQ(fs_mount(&fs, tmp_img, false), 0);
    CHECK_EQ(inode_read(&fs, EXT4_JOURNAL_INO, &jnl_ino), 0);
    CHECK_EQ(ext_map(&fs, EXT4_JOURNAL_INO, &jnl_ino, 0u, &pblk, &ext_len), 0);
    CHECK(pblk != 0u);
    CHECK_EQ(bdev_read(&fs.dev, pblk, blk), 0);
    jsb = (journal_superblock_t *)blk;
    set_be32(&jsb->s_start, 1u);
    CHECK_EQ(bdev_write(&fs.dev, pblk, blk), 0);

    CHECK_EQ(backup_save(&fs, bkp_path), -EBUSY);
    fs_unmount(&fs);

    unlink(tmp_img);
    unlink(bkp_path);
}

int main(void)
{
    RUN_TEST(test_backup_save_restore);
    RUN_TEST(test_backup_refuses_nonempty_journal);
    TEST_SUMMARY();
}
