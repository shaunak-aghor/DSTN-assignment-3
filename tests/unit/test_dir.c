#include "dir.h"
#include "byteorder.h"
#include "check.h"
#include "csum.h"
#include "ext4_disk.h"
#include "extent.h"
#include "fs.h"
#include "inode.h"
#include "super.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct collect_ctx {
    int seen_dot;
    int seen_dotdot;
    int seen_lpf;
    int seen_mkdir;
};

static int collect_cb(uint32_t ino, uint8_t file_type, const char *name,
                      size_t name_len, void *arg)
{
    struct collect_ctx *ctx = (struct collect_ctx *)arg;

    (void)name_len;

    if (strcmp(name, ".") == 0) {
        CHECK_EQ(ino, EXT4_ROOT_INO);
        CHECK_EQ(file_type, EXT4_FT_DIR);
        ctx->seen_dot++;
    } else if (strcmp(name, "..") == 0) {
        CHECK_EQ(ino, EXT4_ROOT_INO);
        CHECK_EQ(file_type, EXT4_FT_DIR);
        ctx->seen_dotdot++;
    } else if (strcmp(name, "lost+found") == 0) {
        CHECK_EQ(ino, EXT4_GOOD_OLD_FIRST_INO);
        CHECK_EQ(file_type, EXT4_FT_DIR);
        ctx->seen_lpf++;
    } else if (strcmp(name, "sub_by_debugfs") == 0) {
        CHECK_EQ(file_type, EXT4_FT_DIR);
        ctx->seen_mkdir++;
    }

    return 0;
}

static void test_dir_root_and_debugfs_mkdir(void)
{
    char tmp_img[64];
    char cmd[256];
    struct fs fs;
    struct collect_ctx ctx;
    uint32_t found = 0;

    /* make test creates the images first; a missing image is a failure. */
    CHECK(access("tests/images/base.img", F_OK) == 0);
    if (access("tests/images/base.img", F_OK) != 0) {
        return;
    }

    strcpy(tmp_img, "/tmp/test_dir_img_XXXXXX");
    close(mkstemp(tmp_img));
    snprintf(cmd, sizeof(cmd),
             "cp tests/images/base.img %s && "
             "debugfs -w -R 'mkdir sub_by_debugfs' %s >/dev/null 2>&1",
             tmp_img, tmp_img);
    CHECK_EQ(system(cmd), 0);

    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, tmp_img, false), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK_EQ(gdt_load(&fs), 0);

    memset(&ctx, 0, sizeof(ctx));
    CHECK_EQ(dir_iterate(&fs, EXT4_ROOT_INO, collect_cb, &ctx), 0);
    CHECK_EQ(ctx.seen_dot, 1);
    CHECK_EQ(ctx.seen_dotdot, 1);
    CHECK_EQ(ctx.seen_lpf, 1);
    CHECK_EQ(ctx.seen_mkdir, 1);

    CHECK_EQ(dir_lookup(&fs, EXT4_ROOT_INO, ".", &found), 0);
    CHECK_EQ(found, EXT4_ROOT_INO);
    CHECK_EQ(dir_lookup(&fs, EXT4_ROOT_INO, "lost+found", &found), 0);
    CHECK_EQ(found, EXT4_GOOD_OLD_FIRST_INO);
    CHECK_EQ(dir_lookup(&fs, EXT4_ROOT_INO, "sub_by_debugfs", &found), 0);
    CHECK(found > EXT4_GOOD_OLD_FIRST_INO);
    CHECK_EQ(dir_lookup(&fs, EXT4_ROOT_INO, "does_not_exist", &found), -ENOENT);

    gdt_free(&fs);
    bdev_close(&fs.dev);
    unlink(tmp_img);
}

static void test_dir_corrupt_reclen(void)
{
    char tmp_img[64];
    char cmd[256];
    struct fs fs;
    struct ext4_inode root;
    uint64_t pblk = 0;
    uint32_t len = 0;
    uint8_t blk[4096];
    struct ext4_dir_entry_2 *de = NULL;
    uint32_t seed = 0;
    uint32_t found = 0;

    /* make test creates the images first; a missing image is a failure. */
    CHECK(access("tests/images/small.img", F_OK) == 0);
    if (access("tests/images/small.img", F_OK) != 0) {
        return;
    }

    strcpy(tmp_img, "/tmp/test_dir_bad_XXXXXX");
    close(mkstemp(tmp_img));
    snprintf(cmd, sizeof(cmd), "cp tests/images/small.img %s", tmp_img);
    CHECK_EQ(system(cmd), 0);

    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, tmp_img, true), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK_EQ(gdt_load(&fs), 0);
    CHECK_EQ(inode_read(&fs, EXT4_ROOT_INO, &root), 0);
    CHECK_EQ(ext_map(&fs, EXT4_ROOT_INO, &root, 0u, &pblk, &len), 0);

    /* Set first entry rec_len = 0 and recompute checksum so rec_len check triggers. */
    CHECK_EQ(bdev_read(&fs.dev, pblk, blk), 0);
    de = (struct ext4_dir_entry_2 *)blk;
    set_le16(&de->rec_len, 0u);
    seed = csum_inode_seed(fs.fs_seed, EXT4_ROOT_INO, le32(root.i_generation));
    CHECK_EQ(csum_dirblk_set(seed, blk, sizeof(blk)), 0);
    CHECK_EQ(bdev_write(&fs.dev, pblk, blk), 0);

    CHECK_EQ(dir_lookup(&fs, EXT4_ROOT_INO, "lost+found", &found), -EIO);

    gdt_free(&fs);
    bdev_close(&fs.dev);
    unlink(tmp_img);
}

int main(void)
{
    RUN_TEST(test_dir_root_and_debugfs_mkdir);
    RUN_TEST(test_dir_corrupt_reclen);
    TEST_SUMMARY();
}
