#include "byteorder.h"
#include "check.h"
#include "dir.h"
#include "ext4_disk.h"
#include "file.h"
#include "fs.h"
#include "fsops.h"
#include "inode.h"
#include "namei.h"
#include "super.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char img[64];

static int fresh_image(void)
{
    char cmd[128];
    int fd = -1;

    strcpy(img, "/tmp/test_rename_XXXXXX");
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

static uint32_t ino_of(struct fs *fs, const char *path)
{
    uint32_t ino = 0;

    CHECK_EQ(namei(fs, path, EXT4_ROOT_INO, false, &ino), 0);
    return ino;
}

static uint16_t links_of(struct fs *fs, const char *path)
{
    struct ext4_inode inode;

    CHECK_EQ(inode_read(fs, ino_of(fs, path), &inode), 0);
    return le16(inode.i_links_count);
}

static void test_rename_cases(void)
{
    struct fs fs;
    struct fs_caller who = {1000u, 1000u};
    uint32_t ino = 0;
    uint32_t f1 = 0;
    uint32_t sub = 0;
    uint32_t dotdot = 0;

    CHECK_EQ(fresh_image(), 0);
    CHECK_EQ(fs_mount(&fs, img, false), 0);
    CHECK_EQ(fs_mkdir(&fs, "/a", 0755u, &who), 0);
    CHECK_EQ(fs_mkdir(&fs, "/b", 0755u, &who), 0);
    CHECK_EQ(fs_mkdir(&fs, "/a/sub", 0755u, &who), 0);
    CHECK_EQ(fs_create(&fs, "/a/f1", 0644u, &who, &f1), 0);
    CHECK_EQ(fs_create(&fs, "/b/old", 0644u, &who, &ino), 0);

    /* A file across directories, replacing a file: the target's inode is freed. */
    CHECK_EQ(do_rename(&fs, "/a/f1", "/b/old", 0u), 0);
    CHECK_EQ_U32(ino_of(&fs, "/b/old"), f1);
    CHECK_EQ(namei(&fs, "/a/f1", EXT4_ROOT_INO, false, &ino), -ENOENT);

    /* A directory to another parent: "..", and the parents' link counts. */
    sub = ino_of(&fs, "/a/sub");
    CHECK_EQ(links_of(&fs, "/a"), 3u);
    CHECK_EQ(do_rename(&fs, "/a/sub", "/b/sub", 0u), 0);
    CHECK_EQ(links_of(&fs, "/a"), 2u);
    CHECK_EQ(links_of(&fs, "/b"), 3u);
    CHECK_EQ(dir_lookup(&fs, sub, "..", &dotdot), 0);
    CHECK_EQ_U32(dotdot, ino_of(&fs, "/b"));

    /* Errors. */
    CHECK_EQ(do_rename(&fs, "/b", "/b/sub/x", 0u), -EINVAL);
    CHECK_EQ(do_rename(&fs, "/b/old", "/a", 0u), -EISDIR);
    CHECK_EQ(do_rename(&fs, "/a", "/b/old", 0u), -ENOTDIR);
    CHECK_EQ(do_rename(&fs, "/a", "/b", 0u), -ENOTEMPTY);
    CHECK_EQ(do_rename(&fs, "/b/old", "/b/sub", NAMEI_RENAME_NOREPLACE), -EEXIST);
    CHECK_EQ(do_rename(&fs, "/b/old", "/c", NAMEI_RENAME_EXCHANGE), -EINVAL);
    CHECK_EQ(do_rename(&fs, "/missing", "/c", 0u), -ENOENT);

    /* A directory replaces an empty directory (/a is empty now). */
    CHECK_EQ(do_rename(&fs, "/b/sub", "/a", 0u), 0);
    CHECK_EQ_U32(ino_of(&fs, "/a"), sub);
    CHECK_EQ(links_of(&fs, "/b"), 2u);
    fs_unmount(&fs);

    CHECK(fsck_clean());
    unlink(img);
}

int main(void)
{
    RUN_TEST(test_rename_cases);
    TEST_SUMMARY();
}
