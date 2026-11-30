#include "alloc.h"
#include "blockdev.h"
#include "byteorder.h"
#include "check.h"
#include "dir.h"
#include "ext4_disk.h"
#include "extent.h"
#include "fs.h"
#include "inode.h"
#include "super.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FILE_COUNT 150

static char img[64];

static int open_fs(struct fs *fs)
{
    int rc = 0;

    memset(fs, 0, sizeof(*fs));
    rc = bdev_open(&fs->dev, img, true);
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

/* e2fsck -fn must report nothing; on failure its messages are shown. */
static bool fsck_clean(void)
{
    char cmd[256];

    snprintf(cmd, sizeof(cmd), "e2fsck -fn %s >/dev/null 2>&1", img);
    if (system(cmd) == 0) {
        return true;
    }
    snprintf(cmd, sizeof(cmd), "e2fsck -fn %s 2>&1 | grep -v '^Pass\\|^e2fsck' | head -12 >&2",
             img);
    if (system(cmd) != 0) {
        fprintf(stderr, "(could not show e2fsck output)\n");
    }
    return false;
}

/* True if debugfs lists name in directory path. */
static bool debugfs_has(const char *path, const char *name)
{
    char cmd[256];

    snprintf(cmd, sizeof(cmd), "debugfs -R 'ls -l %s' %s 2>/dev/null | grep -qw '%s$'", path,
             img, name);
    return system(cmd) == 0;
}

/* A 40-character name, so that about 80 fit in one block. */
static void make_name(char *buf, size_t size, int i)
{
    snprintf(buf, size, "file_with_a_rather_long_name_number_%04d", i);
}

/* Allocate a regular file inode with one link and no data. */
static uint32_t new_file(struct fs *fs)
{
    struct ext4_inode inode;
    uint32_t ino = 0;

    CHECK_EQ(ialloc(fs, EXT4_ROOT_INO, false, &ino), 0);
    memset(&inode, 0, sizeof(inode));
    set_le16(&inode.i_mode, 0100644u);
    set_le16(&inode.i_links_count, 1u);
    set_le16(&inode.i_extra_isize, 32u);
    ext_init_root(&inode);
    CHECK_EQ(inode_write(fs, ino, &inode), 0);
    return ino;
}

static void test_add_and_remove(void)
{
    char cmd[128];
    char name[64];
    struct fs fs;
    struct ext4_inode root;
    struct ext4_inode file;
    uint32_t inos[FILE_COUNT];
    uint32_t found = 0;
    uint32_t removed = 0;
    uint64_t size_before = 0;
    int fd = -1;
    int i = 0;

    strcpy(img, "/tmp/test_dirw_XXXXXX");
    fd = mkstemp(img);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    close(fd);
    snprintf(cmd, sizeof(cmd), "cp tests/images/base.img %s", img);
    CHECK_EQ(system(cmd), 0);

    /* Add 150 entries to the root: the first block fills and a second one is added. */
    CHECK_EQ(open_fs(&fs), 0);
    for (i = 0; i < FILE_COUNT; i++) {
        inos[i] = new_file(&fs);
        make_name(name, sizeof(name), i);
        CHECK_EQ(dir_add(&fs, EXT4_ROOT_INO, name, inos[i], EXT4_FT_REG_FILE), 0);
    }
    CHECK_EQ(inode_read(&fs, EXT4_ROOT_INO, &root), 0);
    CHECK(inode_size(&root) >= 2u * 4096u);

    /* Every name is found; a duplicate and bad names are refused. */
    for (i = 0; i < FILE_COUNT; i++) {
        make_name(name, sizeof(name), i);
        CHECK_EQ(dir_lookup(&fs, EXT4_ROOT_INO, name, &found), 0);
        CHECK_EQ_U32(found, inos[i]);
    }
    make_name(name, sizeof(name), 7);
    CHECK_EQ(dir_add(&fs, EXT4_ROOT_INO, name, inos[7], EXT4_FT_REG_FILE), -EEXIST);
    CHECK_EQ(dir_add(&fs, EXT4_ROOT_INO, "a/b", inos[7], EXT4_FT_REG_FILE), -EINVAL);
    CHECK_EQ(dir_add(&fs, EXT4_ROOT_INO, "", inos[7], EXT4_FT_REG_FILE), -EINVAL);
    close_fs(&fs);

    CHECK(fsck_clean());
    make_name(name, sizeof(name), 149);
    CHECK(debugfs_has("/", name));

    /* Remove the first new entry, one in the middle, and the last one. */
    CHECK_EQ(open_fs(&fs), 0);
    CHECK_EQ(inode_read(&fs, EXT4_ROOT_INO, &root), 0);
    size_before = inode_size(&root);
    for (i = 0; i < FILE_COUNT; i++) {
        if (i != 0 && i != 75 && i != FILE_COUNT - 1) {
            continue;
        }
        make_name(name, sizeof(name), i);
        CHECK_EQ(dir_remove(&fs, EXT4_ROOT_INO, name, &removed), 0);
        CHECK_EQ_U32(removed, inos[i]);
        CHECK_EQ(dir_lookup(&fs, EXT4_ROOT_INO, name, &found), -ENOENT);

        /* As unlink does: the last link is gone, so the count is 0, then free. */
        CHECK_EQ(inode_read(&fs, removed, &file), 0);
        set_le16(&file.i_links_count, 0u);
        CHECK_EQ(inode_write(&fs, removed, &file), 0);
        CHECK_EQ(ifree(&fs, removed, false), 0);
    }
    CHECK_EQ(dir_remove(&fs, EXT4_ROOT_INO, "not-there", &removed), -ENOENT);
    CHECK_EQ(dir_remove(&fs, EXT4_ROOT_INO, "..", &removed), -EINVAL);

    /* The freed space is reused: a new entry does not grow the directory. */
    CHECK_EQ(dir_add(&fs, EXT4_ROOT_INO, "reused", new_file(&fs), EXT4_FT_REG_FILE), 0);
    CHECK_EQ(inode_read(&fs, EXT4_ROOT_INO, &root), 0);
    CHECK(inode_size(&root) == size_before);
    close_fs(&fs);

    CHECK(fsck_clean());
    make_name(name, sizeof(name), 0);
    CHECK(!debugfs_has("/", name));
    CHECK(debugfs_has("/", "reused"));
    unlink(img);
}

static void test_init_and_is_empty(void)
{
    char cmd[128];
    struct fs fs;
    struct ext4_inode dir;
    struct ext4_inode root;
    uint32_t dir_ino = 0;
    uint32_t found = 0;
    int fd = -1;

    strcpy(img, "/tmp/test_dirw_XXXXXX");
    fd = mkstemp(img);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    close(fd);
    snprintf(cmd, sizeof(cmd), "cp tests/images/base.img %s", img);
    CHECK_EQ(system(cmd), 0);

    /* A new directory: "." and "..", two links, and an entry in the parent (mkdir). */
    CHECK_EQ(open_fs(&fs), 0);
    CHECK_EQ(ialloc(&fs, EXT4_ROOT_INO, true, &dir_ino), 0);
    memset(&dir, 0, sizeof(dir));
    set_le16(&dir.i_mode, 040755u);
    set_le16(&dir.i_links_count, 2u);
    set_le16(&dir.i_extra_isize, 32u);
    ext_init_root(&dir);
    CHECK_EQ(dir_init(&fs, dir_ino, &dir, EXT4_ROOT_INO), 0);
    CHECK_EQ(inode_write(&fs, dir_ino, &dir), 0);
    CHECK_EQ(dir_add(&fs, EXT4_ROOT_INO, "sub", dir_ino, EXT4_FT_DIR), 0);
    CHECK_EQ(inode_read(&fs, EXT4_ROOT_INO, &root), 0);
    set_le16(&root.i_links_count, (uint16_t)(le16(root.i_links_count) + 1u));
    CHECK_EQ(inode_write(&fs, EXT4_ROOT_INO, &root), 0);

    CHECK_EQ(dir_lookup(&fs, dir_ino, "..", &found), 0);
    CHECK_EQ_U32(found, EXT4_ROOT_INO);
    CHECK_EQ(dir_is_empty(&fs, dir_ino), 1);
    CHECK_EQ(dir_is_empty(&fs, EXT4_ROOT_INO), 0);
    close_fs(&fs);

    CHECK(fsck_clean());
    CHECK(debugfs_has("/", "sub"));
    unlink(img);
}

int main(void)
{
    RUN_TEST(test_add_and_remove);
    RUN_TEST(test_init_and_is_empty);
    TEST_SUMMARY();
}
