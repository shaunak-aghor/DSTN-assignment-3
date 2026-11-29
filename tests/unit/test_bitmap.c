#include "bitmap.h"
#include "blockdev.h"
#include "byteorder.h"
#include "check.h"
#include "ext4_disk.h"
#include "fs.h"
#include "super.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Open the image like the mount sequence does: superblock, then group descriptors. */
static int open_fs(struct fs *fs, const char *path, bool writable)
{
    int rc = 0;

    memset(fs, 0, sizeof(*fs));
    fs->readonly = !writable;
    rc = bdev_open(&fs->dev, path, writable);
    if (rc < 0) {
        return rc;
    }
    rc = sb_load(fs);
    if (rc < 0) {
        bdev_close(&fs->dev);
        return rc;
    }
    rc = gdt_load(fs);
    if (rc < 0) {
        bdev_close(&fs->dev);
    }
    return rc;
}

static void close_fs(struct fs *fs)
{
    gdt_free(fs);
    bdev_close(&fs->dev);
}

static void test_bit_operations(void)
{
    uint8_t bm[4] = {0, 0, 0, 0};
    uint32_t found = 0;

    bmp_set(bm, 0);
    bmp_set(bm, 9);
    CHECK(bmp_test(bm, 0));
    CHECK(bmp_test(bm, 9));
    CHECK(!bmp_test(bm, 1));
    CHECK_EQ(bm[0], 0x01u);
    CHECK_EQ(bm[1], 0x02u);

    CHECK_EQ(bmp_find_zero(bm, 0, 32, &found), 0);
    CHECK_EQ_U32(found, 1u);
    CHECK_EQ(bmp_find_zero(bm, 9, 32, &found), 0);
    CHECK_EQ_U32(found, 10u);

    bmp_clear(bm, 9);
    CHECK(!bmp_test(bm, 9));

    memset(bm, 0xFF, sizeof(bm));
    CHECK_EQ(bmp_find_zero(bm, 0, 32, &found), -ENOSPC);
}

/* Copy the base image to a temporary file; returns 0 on success. */
static int copy_base_image(char *path)
{
    char cmd[256];
    int fd = -1;

    strcpy(path, "/tmp/test_bitmap_XXXXXX");
    fd = mkstemp(path);
    if (fd < 0) {
        return -1;
    }
    close(fd);
    snprintf(cmd, sizeof(cmd), "cp tests/images/base.img %s", path);
    return system(cmd);
}

/*
 * Compare our block bitmap of group g with "debugfs testb", which reads the
 * bitmap through libext2fs (also for BLOCK_UNINIT groups).
 */
static void compare_group_with_debugfs(struct fs *fs, const char *img, uint32_t g)
{
    uint8_t buf[4096];
    char cmd[256];
    char line[128];
    FILE *pipe = NULL;
    uint32_t first = group_first_block(fs, g);
    uint32_t count = group_block_count(fs, g);
    uint32_t checked = 0;
    uint32_t mismatches = 0;

    uint32_t query_first = first;
    uint32_t query_count = count;

    CHECK_EQ(bmp_load_block(fs, g, buf), 0);

    /* debugfs refuses block 0; it holds the superblock and is always in use. */
    if (first == 0u) {
        CHECK(bmp_test(buf, 0));
        checked++;
        query_first = 1u;
        query_count = count - 1u;
    }

    snprintf(cmd, sizeof(cmd), "debugfs -R 'testb %u %u' %s 2>/dev/null", query_first,
             query_count, img);
    pipe = popen(cmd, "r");
    CHECK(pipe != NULL);
    if (pipe == NULL) {
        return;
    }
    while (fgets(line, sizeof(line), pipe) != NULL) {
        unsigned int blk = 0;
        bool used = strstr(line, "marked in use") != NULL;

        if (sscanf(line, "Block %u", &blk) != 1) {
            continue;
        }
        if (bmp_test(buf, blk - first) != used) {
            mismatches++;
        }
        checked++;
    }
    pclose(pipe);

    if (mismatches != 0u) {
        fprintf(stderr, "group %u: %u of %u bits differ from debugfs\n", g, mismatches, checked);
    }
    CHECK_EQ_U32(checked, count);
    CHECK_EQ_U32(mismatches, 0u);
}

/* Count the 0 bits of the first n bits of a bitmap. */
static uint32_t count_free(const uint8_t *buf, uint32_t n)
{
    uint32_t bit = 0;
    uint32_t free_bits = 0;

    for (bit = 0; bit < n; bit++) {
        if (!bmp_test(buf, bit)) {
            free_bits++;
        }
    }
    return free_bits;
}

static void test_load_matches_debugfs(void)
{
    char img[64];
    struct fs fs;
    uint8_t buf[4096];
    uint32_t g = 0;
    uint32_t ipg = 0;

    CHECK_EQ(copy_base_image(img), 0);
    CHECK_EQ(open_fs(&fs, img, false), 0);
    ipg = le32(fs.sb.s_inodes_per_group);

    /* Group 1 of base.img is BLOCK_UNINIT, so its bitmap is built in memory. */
    CHECK((le16(fs.gd[1].bg_flags) & EXT4_BG_BLOCK_UNINIT) != 0u);

    for (g = 0; g < fs.n_groups; g++) {
        compare_group_with_debugfs(&fs, img, g);

        /* The number of 0 bits equals the free counts of the descriptor (1.2). */
        CHECK_EQ(bmp_load_block(&fs, g, buf), 0);
        CHECK_EQ_U32(count_free(buf, group_block_count(&fs, g)),
                     le16(fs.gd[g].bg_free_blocks_count_lo));
        CHECK_EQ(bmp_load_inode(&fs, g, buf), 0);
        CHECK_EQ_U32(count_free(buf, ipg), le16(fs.gd[g].bg_free_inodes_count_lo));

        /* Bits after the last inode of the group are padding and set. */
        CHECK(bmp_test(buf, ipg));
    }

    close_fs(&fs);
    unlink(img);
}

static void test_store_keeps_image_clean(void)
{
    char img[64];
    char cmd[256];
    struct fs fs;
    uint8_t buf[4096];
    uint32_t g = 0;

    CHECK_EQ(copy_base_image(img), 0);
    CHECK_EQ(open_fs(&fs, img, true), 0);

    /* Write every bitmap back; UNINIT flags are cleared, the content stays equal. */
    for (g = 0; g < fs.n_groups; g++) {
        CHECK_EQ(bmp_load_block(&fs, g, buf), 0);
        CHECK_EQ(bmp_store_block(&fs, g, buf), 0);
        CHECK_EQ(bmp_load_inode(&fs, g, buf), 0);
        CHECK_EQ(bmp_store_inode(&fs, g, buf), 0);
    }
    CHECK((le16(fs.gd[1].bg_flags) & EXT4_BG_BLOCK_UNINIT) == 0u);
    close_fs(&fs);

    snprintf(cmd, sizeof(cmd), "e2fsck -fn %s >/dev/null 2>&1", img);
    CHECK_EQ(system(cmd), 0);

    /* The stored bitmaps are read back from disk and still match debugfs. */
    CHECK_EQ(open_fs(&fs, img, false), 0);
    for (g = 0; g < fs.n_groups; g++) {
        compare_group_with_debugfs(&fs, img, g);
    }
    close_fs(&fs);
    unlink(img);
}

static void test_bad_checksum_is_eio(void)
{
    char img[64];
    struct fs fs;
    uint8_t buf[4096];
    uint32_t blk = 0;
    uint8_t byte = 0;
    int fd = -1;

    CHECK_EQ(copy_base_image(img), 0);
    CHECK_EQ(open_fs(&fs, img, false), 0);
    blk = gd_block_bitmap(&fs, 0);
    close_fs(&fs);

    /* Flip one bit in the block bitmap of group 0 (a free block near the end). */
    fd = open(img, O_RDWR);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    CHECK_EQ(pread(fd, &byte, 1, (off_t)blk * 4096 + 1000), (ssize_t)1);
    byte = (uint8_t)(byte ^ 0x01u);
    CHECK_EQ(pwrite(fd, &byte, 1, (off_t)blk * 4096 + 1000), (ssize_t)1);
    close(fd);

    CHECK_EQ(open_fs(&fs, img, false), 0);
    CHECK_EQ(bmp_load_block(&fs, 0, buf), -EIO);
    close_fs(&fs);
    unlink(img);
}

/* A read-only filesystem refuses to store a bitmap and leaves the descriptor alone. */
static void test_store_readonly_refused(void)
{
    char img[64];
    struct fs fs;
    struct ext4_group_desc before;
    uint8_t buf[4096];

    CHECK_EQ(copy_base_image(img), 0);
    CHECK_EQ(open_fs(&fs, img, false), 0);
    CHECK_EQ(bmp_load_block(&fs, 1, buf), 0);
    before = fs.gd[1];
    CHECK_EQ(bmp_store_block(&fs, 1, buf), -EROFS);
    CHECK_EQ(bmp_store_inode(&fs, 1, buf), -EROFS);
    CHECK(memcmp(&before, &fs.gd[1], sizeof(before)) == 0);
    close_fs(&fs);
    unlink(img);
}

int main(void)
{
    RUN_TEST(test_bit_operations);
    RUN_TEST(test_load_matches_debugfs);
    RUN_TEST(test_store_keeps_image_clean);
    RUN_TEST(test_bad_checksum_is_eio);
    RUN_TEST(test_store_readonly_refused);
    TEST_SUMMARY();
}
