#include "byteorder.h"
#include "check.h"
#include "ext4_disk.h"
#include "fs.h"
#include "fsops.h"
#include "inode.h"
#include "namei.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char img[64];

static int fresh_image(void)
{
    char cmd[128];
    int fd = -1;

    strcpy(img, "/tmp/test_links_XXXXXX");
    fd = mkstemp(img);
    if (fd < 0) {
        return -1;
    }
    close(fd);
    snprintf(cmd, sizeof(cmd), "cp tests/images/base.img %s", img);
    return system(cmd);
}

static bool fsck_clean(void)
{
    char cmd[128];

    snprintf(cmd, sizeof(cmd), "e2fsck -fn %s >/dev/null 2>&1", img);
    return system(cmd) == 0;
}

static uint16_t links_of(struct fs *fs, uint32_t ino)
{
    struct ext4_inode inode;

    CHECK_EQ(inode_read(fs, ino, &inode), 0);
    return le16(inode.i_links_count);
}

static void test_hard_links(void)
{
    struct fs fs;
    struct fs_caller who = {1000u, 1000u};
    uint32_t ino = 0;
    uint32_t found = 0;

    CHECK_EQ(fresh_image(), 0);
    CHECK_EQ(fs_mount(&fs, img, false), 0);
    CHECK_EQ(fs_create(&fs, "/a", 0644u, &who, &ino), 0);
    CHECK_EQ(fs_mkdir(&fs, "/d", 0755u, &who), 0);

    /* link adds a name with the same inode and one more link. */
    CHECK_EQ(do_link(&fs, "/a", "/d/b"), 0);
    CHECK_EQ(namei(&fs, "/d/b", EXT4_ROOT_INO, false, &found), 0);
    CHECK_EQ_U32(found, ino);
    CHECK_EQ(links_of(&fs, ino), 2u);

    /* Errors: existing name, directory, missing source. */
    CHECK_EQ(do_link(&fs, "/a", "/d/b"), -EEXIST);
    CHECK_EQ(do_link(&fs, "/d", "/d2"), -EPERM);
    CHECK_EQ(do_link(&fs, "/missing", "/x"), -ENOENT);

    /* Removing one name keeps the inode; removing the last frees it. */
    CHECK_EQ(fs_unlink(&fs, "/a"), 0);
    CHECK_EQ(links_of(&fs, ino), 1u);
    CHECK_EQ(namei(&fs, "/d/b", EXT4_ROOT_INO, false, &found), 0);
    fs_unmount(&fs);
    CHECK(fsck_clean());

    CHECK_EQ(fs_mount(&fs, img, false), 0);
    CHECK_EQ(fs_unlink(&fs, "/d/b"), 0);
    fs_unmount(&fs);
    CHECK(fsck_clean());
    unlink(img);
}

static void test_symlinks(void)
{
    struct fs fs;
    struct ext4_inode inode;
    char long_target[300];
    char too_long[5000];
    char buf[400];
    uint32_t ino = 0;

    memset(long_target, 'x', sizeof(long_target) - 1u);
    long_target[sizeof(long_target) - 1u] = '\0';
    memset(too_long, 'y', sizeof(too_long) - 1u);
    too_long[sizeof(too_long) - 1u] = '\0';

    CHECK_EQ(fresh_image(), 0);
    CHECK_EQ(fs_mount(&fs, img, false), 0);

    /* A short target is a fast link: in i_block, no EXTENTS flag, no blocks. */
    CHECK_EQ(do_symlink(&fs, "docs/a.txt", "/fast", 1000u, 1000u), 0);
    CHECK_EQ(namei(&fs, "/fast", EXT4_ROOT_INO, false, &ino), 0);
    CHECK_EQ(inode_read(&fs, ino, &inode), 0);
    CHECK(inode_is_symlink(&inode));
    CHECK(!inode_uses_extents(&inode));
    CHECK_EQ_U32(le32(inode.i_blocks_lo), 0u);
    CHECK_EQ(do_readlink(&fs, ino, buf, sizeof(buf)), 10);
    CHECK(strcmp(buf, "docs/a.txt") == 0);

    /* A long target is a slow link: one data block mapped by an extent. */
    CHECK_EQ(do_symlink(&fs, long_target, "/slow", 1000u, 1000u), 0);
    CHECK_EQ(namei(&fs, "/slow", EXT4_ROOT_INO, false, &ino), 0);
    CHECK_EQ(inode_read(&fs, ino, &inode), 0);
    CHECK(inode_uses_extents(&inode));
    CHECK_EQ_U32(le32(inode.i_blocks_lo), 8u);
    CHECK_EQ(do_readlink(&fs, ino, buf, sizeof(buf)), 299);
    CHECK(strcmp(buf, long_target) == 0);

    /* Errors: existing name, a target of a whole block or more. */
    CHECK_EQ(do_symlink(&fs, "t", "/fast", 1000u, 1000u), -EEXIST);
    CHECK_EQ(do_symlink(&fs, too_long, "/huge", 1000u, 1000u), -ENAMETOOLONG);

    /* Unlinking a slow link frees its block. */
    CHECK_EQ(fs_unlink(&fs, "/slow"), 0);
    fs_unmount(&fs);
    CHECK(fsck_clean());
    unlink(img);
}

int main(void)
{
    RUN_TEST(test_hard_links);
    RUN_TEST(test_symlinks);
    TEST_SUMMARY();
}
