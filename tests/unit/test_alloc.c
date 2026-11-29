#include "alloc.h"
#include "blockdev.h"
#include "byteorder.h"
#include "check.h"
#include "ext4_disk.h"
#include "fs.h"
#include "inode.h"
#include "super.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char img[64];

/* Open the image like the mount sequence does: superblock, then group descriptors. */
static int open_fs(struct fs *fs, bool writable)
{
    int rc = 0;

    memset(fs, 0, sizeof(*fs));
    fs->readonly = !writable;
    rc = bdev_open(&fs->dev, img, writable);
    if (rc < 0) {
        return rc;
    }
    rc = sb_load(fs);
    if (rc == 0) {
        rc = gdt_load(fs);
    }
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

static int fresh_image(void)
{
    char cmd[128];
    int fd = -1;

    strcpy(img, "/tmp/test_alloc_XXXXXX");
    fd = mkstemp(img);
    if (fd < 0) {
        return -1;
    }
    close(fd);
    snprintf(cmd, sizeof(cmd), "cp tests/images/base.img %s", img);
    return system(cmd);
}

/* Run a shell command and read one unsigned number from its output. */
static unsigned long number_from(const char *cmd)
{
    FILE *pipe = popen(cmd, "r");
    unsigned long value = 0;

    CHECK(pipe != NULL);
    if (pipe == NULL) {
        return 0;
    }
    CHECK_EQ(fscanf(pipe, "%lu", &value), 1);
    pclose(pipe);
    return value;
}

/* A "Name: value" field of dumpe2fs -h, for example "Free blocks". */
static unsigned long dumpe2fs_field(const char *name)
{
    char cmd[256];

    snprintf(cmd, sizeof(cmd), "dumpe2fs -h %s 2>/dev/null | sed -n 's/^%s:[[:space:]]*//p'",
             img, name);
    return number_from(cmd);
}

static bool debugfs_block_in_use(uint64_t blk)
{
    char cmd[256];
    char line[128];
    FILE *pipe = NULL;
    bool used = false;

    snprintf(cmd, sizeof(cmd), "debugfs -R 'testb %llu' %s 2>/dev/null", (unsigned long long)blk,
             img);
    pipe = popen(cmd, "r");
    if (pipe == NULL) {
        return false;
    }
    if (fgets(line, sizeof(line), pipe) != NULL) {
        used = strstr(line, "marked in use") != NULL;
    }
    pclose(pipe);
    return used;
}

static bool fsck_clean(void)
{
    char cmd[128];

    snprintf(cmd, sizeof(cmd), "e2fsck -fn %s >/dev/null 2>&1", img);
    return system(cmd) == 0;
}

static void test_ialloc_and_ifree(void)
{
    struct fs fs;
    struct ext4_inode inode;
    unsigned long free_inodes = 0;
    uint32_t file_ino = 0;
    uint32_t dir_ino = 0;

    CHECK_EQ(fresh_image(), 0);
    free_inodes = dumpe2fs_field("Free inodes");
    CHECK_EQ(open_fs(&fs, true), 0);

    /* A file goes to the parent's group: the first free inode of group 0 (after 11). */
    CHECK_EQ(ialloc(&fs, EXT4_ROOT_INO, false, &file_ino), 0);
    CHECK_EQ_U32(file_ino, 12u);
    CHECK_EQ(inode_read(&fs, file_ino, &inode), 0);
    CHECK_EQ_U32(le16(inode.i_mode), 0u);

    /*
     * A directory goes to a group with at least average free inodes and the fewest
     * directories: group 0 has root and lost+found, so group 1 (INODE_UNINIT) wins.
     */
    CHECK_EQ(ialloc(&fs, EXT4_ROOT_INO, true, &dir_ino), 0);
    CHECK_EQ_U32(dir_ino, 8193u);
    CHECK((le16(fs.gd[1].bg_flags) & EXT4_BG_INODE_UNINIT) == 0u);
    CHECK_EQ_U32(le16(fs.gd[1].bg_used_dirs_count_lo), 1u);
    CHECK_EQ_U32(le16(fs.gd[1].bg_itable_unused_lo), 8191u);
    close_fs(&fs);

    /* The superblock and descriptors on disk show the two allocations. */
    CHECK_EQ(dumpe2fs_field("Free inodes"), free_inodes - 2u);

    /* Release both: counts return, i_dtime is set, the image is clean. */
    CHECK_EQ(open_fs(&fs, true), 0);
    CHECK_EQ(ifree(&fs, file_ino, false), 0);
    CHECK_EQ(ifree(&fs, dir_ino, true), 0);
    CHECK_EQ(ifree(&fs, file_ino, false), -EINVAL);
    CHECK_EQ(ifree(&fs, EXT4_ROOT_INO, true), -EINVAL);
    CHECK_EQ(inode_read(&fs, file_ino, &inode), 0);
    CHECK(le32(inode.i_dtime) != 0u);
    CHECK_EQ_U32(le16(fs.gd[1].bg_used_dirs_count_lo), 0u);
    close_fs(&fs);

    CHECK_EQ(dumpe2fs_field("Free inodes"), free_inodes);
    CHECK(fsck_clean());
    unlink(img);
}

static void test_balloc_and_bfree(void)
{
    struct fs fs;
    unsigned long free_blocks = 0;
    uint64_t start = 0;
    uint64_t second = 0;
    uint64_t uninit_start = 0;
    uint64_t big_start = 0;
    uint32_t got = 0;
    uint32_t got2 = 0;
    uint32_t got_big = 0;

    CHECK_EQ(fresh_image(), 0);
    free_blocks = dumpe2fs_field("Free blocks");
    CHECK_EQ(open_fs(&fs, true), 0);

    /* Step 1: a free run that starts exactly at the goal. */
    CHECK_EQ(balloc(&fs, 6000u, 10u, &start, &got), 0);
    CHECK(start == 6000u);
    CHECK_EQ_U32(got, 10u);

    /* Growing at the end: goal = the block after the last one, so the run continues. */
    CHECK_EQ(balloc(&fs, start + got, 5u, &second, &got2), 0);
    CHECK(second == start + got);
    CHECK_EQ_U32(got2, 5u);

    /* Step 2: the goal is in use, so the first free run after it is taken. */
    CHECK_EQ(balloc(&fs, 6000u, 3u, &big_start, &got_big), 0);
    CHECK(big_start == 6015u);
    CHECK_EQ(bfree(&fs, big_start, got_big), 0);

    /* A goal in the BLOCK_UNINIT group 1: its bitmap is created, the flag is cleared. */
    CHECK((le16(fs.gd[1].bg_flags) & EXT4_BG_BLOCK_UNINIT) != 0u);
    CHECK_EQ(balloc(&fs, 9000u, 4u, &uninit_start, &got), 0);
    CHECK(uninit_start == 9000u);
    CHECK((le16(fs.gd[1].bg_flags) & EXT4_BG_BLOCK_UNINIT) == 0u);

    /* Step 3: no run of the full length; the longest run is returned, shorter. */
    CHECK_EQ(balloc(&fs, 0u, 30000u, &big_start, &got_big), 0);
    CHECK(got_big > 0u && got_big < 30000u);
    close_fs(&fs);

    CHECK(debugfs_block_in_use(6000u));
    CHECK(debugfs_block_in_use(6014u));
    CHECK(!debugfs_block_in_use(6015u));
    CHECK(debugfs_block_in_use(9003u));
    CHECK_EQ(dumpe2fs_field("Free blocks"), free_blocks - 15u - 4u - got_big);

    /* Release everything: counts return and the image is clean. */
    CHECK_EQ(open_fs(&fs, true), 0);
    CHECK_EQ(bfree(&fs, start, 15u), 0);
    CHECK_EQ(bfree(&fs, uninit_start, 4u), 0);
    CHECK_EQ(bfree(&fs, big_start, got_big), 0);
    CHECK_EQ(bfree(&fs, start, 1u), -EINVAL);
    close_fs(&fs);

    CHECK(!debugfs_block_in_use(6000u));
    CHECK_EQ(dumpe2fs_field("Free blocks"), free_blocks);
    CHECK(fsck_clean());
    unlink(img);
}

int main(void)
{
    RUN_TEST(test_ialloc_and_ifree);
    RUN_TEST(test_balloc_and_bfree);
    TEST_SUMMARY();
}
