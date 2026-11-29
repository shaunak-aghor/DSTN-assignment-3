#include "file.h"
#include "byteorder.h"
#include "check.h"
#include "fs.h"
#include "inode.h"
#include "super.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint32_t find_first_new_inode(struct fs *fs)
{
    uint32_t ino = EXT4_GOOD_OLD_FIRST_INO + 1u;
    uint32_t max_ino = le32(fs->sb.s_inodes_count);
    struct ext4_inode inode;

    for (; ino <= max_ino; ino++) {
        if (inode_read(fs, ino, &inode) == 0 && inode_is_reg(&inode)) {
            return ino;
        }
    }
    return 0u;
}

static void test_file_read_debugfs_cat(void)
{
    char tmp_img[64];
    char cmd[512];
    uint8_t src[16384];
    uint8_t cat_buf[16384];
    uint8_t read_buf[16384];
    FILE *fp = NULL;
    struct fs fs;
    uint32_t ino = 0;
    size_t i = 0;

    /* make test creates the images first; a missing image is a failure. */
    CHECK(access("tests/images/small.img", F_OK) == 0);
    if (access("tests/images/small.img", F_OK) != 0) {
        return;
    }

    for (i = 0; i < sizeof(src); i++) {
        src[i] = (uint8_t)((i * 73u + 19u) & 0xFFu);
    }

    fp = fopen("/tmp/test_file_src.bin", "wb");
    CHECK(fp != NULL);
    if (fp == NULL) {
        return;
    }
    CHECK_EQ(fwrite(src, 1, sizeof(src), fp), sizeof(src));
    fclose(fp);

    strcpy(tmp_img, "/tmp/test_file_img_XXXXXX");
    close(mkstemp(tmp_img));

    /* Write a 16 KiB file and punch block 1 (bytes 4096..8191) to test sparse holes. */
    snprintf(cmd, sizeof(cmd),
             "cp tests/images/small.img %s && "
             "debugfs -w -R 'write /tmp/test_file_src.bin sparse.bin' %s >/dev/null 2>&1 && "
             "debugfs -w -R 'punch sparse.bin 1 2' %s >/dev/null 2>&1 && "
             "debugfs -R 'cat sparse.bin' %s > /tmp/test_file_cat.bin 2>/dev/null",
             tmp_img, tmp_img, tmp_img, tmp_img);
    CHECK_EQ(system(cmd), 0);

    fp = fopen("/tmp/test_file_cat.bin", "rb");
    CHECK(fp != NULL);
    if (fp == NULL) {
        unlink("/tmp/test_file_src.bin");
        unlink(tmp_img);
        return;
    }
    CHECK_EQ(fread(cat_buf, 1, sizeof(cat_buf), fp), sizeof(cat_buf));
    fclose(fp);

    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, tmp_img, false), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK_EQ(gdt_load(&fs), 0);

    ino = find_first_new_inode(&fs);
    CHECK(ino != 0u);

    /* Read in two unaligned chunks and compare against debugfs cat output. */
    memset(read_buf, 0xCC, sizeof(read_buf));
    CHECK_EQ(file_read(&fs, ino, read_buf, 5000u, 0u), (ssize_t)5000);
    CHECK_EQ(file_read(&fs, ino, read_buf + 5000u, 15000u, 5000u),
             (ssize_t)(sizeof(read_buf) - 5000u));
    CHECK_EQ(memcmp(read_buf, cat_buf, sizeof(cat_buf)), 0);

    /* Reading at or past EOF returns 0. */
    CHECK_EQ(file_read(&fs, ino, read_buf, 100u, sizeof(src)), (ssize_t)0);

    gdt_free(&fs);
    bdev_close(&fs.dev);
    unlink("/tmp/test_file_src.bin");
    unlink("/tmp/test_file_cat.bin");
    unlink(tmp_img);
}

int main(void)
{
    RUN_TEST(test_file_read_debugfs_cat);
    TEST_SUMMARY();
}
