#include "byteorder.h"
#include "check.h"
#include "ext4_disk.h"
#include "fs.h"
#include "fsops.h"
#include "inode.h"
#include "journal.h"
#include "orphan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char img[64];

static int fresh_image(void)
{
    char cmd[128];
    int fd = -1;

    strcpy(img, "/tmp/test_orphan_XXXXXX");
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

static void test_unlink_while_open(void)
{
    struct fs fs;
    struct fs_caller who = {1000u, 1000u};
    struct ext4_inode inode;
    char buf[16];
    uint32_t free_before = 0;
    uint32_t ino = 0;

    CHECK_EQ(fresh_image(), 0);
    CHECK_EQ(fs_mount(&fs, img, false), 0);
    free_before = le32(fs.sb.s_free_inodes_count);
    CHECK_EQ(fs_create(&fs, "/f", 0644u, &who, &ino), 0);
    CHECK_EQ(fs_file_opened(&fs, ino), 0);
    CHECK_EQ(fs_write(&fs, ino, "orphan data", 11, 0), (ssize_t)11);

    /* The last name goes, the file is open: it waits on the orphan list (2.5). */
    CHECK_EQ(fs_unlink(&fs, "/f"), 0);
    CHECK_EQ_U32(le32(fs.sb.s_last_orphan), ino);
    CHECK_EQ(inode_read(&fs, ino, &inode), 0);
    CHECK_EQ(le16(inode.i_links_count), 0u);
    CHECK_EQ(fs_read(&fs, ino, buf, sizeof(buf), 0), (ssize_t)11);

    /* The last close frees it. */
    CHECK_EQ(fs_release(&fs, ino), 0);
    CHECK_EQ_U32(le32(fs.sb.s_last_orphan), 0u);
    CHECK_EQ_U32(le32(fs.sb.s_free_inodes_count), free_before);
    fs_unmount(&fs);
    CHECK(fsck_clean());
    unlink(img);
}

static void test_cleanup_at_mount(void)
{
    struct fs fs;
    struct fs_caller who = {1000u, 1000u};
    uint32_t free_before = 0;
    uint32_t ino = 0;

    CHECK_EQ(fresh_image(), 0);
    CHECK_EQ(fs_mount(&fs, img, false), 0);
    free_before = le32(fs.sb.s_free_inodes_count);
    CHECK_EQ(fs_create(&fs, "/g", 0644u, &who, &ino), 0);
    CHECK_EQ(fs_file_opened(&fs, ino), 0);
    CHECK_EQ(fs_write(&fs, ino, "x", 1, 0), (ssize_t)1);
    CHECK_EQ(fs_unlink(&fs, "/g"), 0);

    /* Stop while the file is still open, as after a crash: the orphan stays on disk. */
    fs_unmount(&fs);

    /* The next mount finishes the delete (mount sequence, step 4). */
    CHECK_EQ(fs_mount(&fs, img, false), 0);
    CHECK_EQ_U32(le32(fs.sb.s_last_orphan), 0u);
    CHECK_EQ_U32(le32(fs.sb.s_free_inodes_count), free_before);
    fs_unmount(&fs);
    CHECK(fsck_clean());
    unlink(img);
}

static void test_list_order(void)
{
    struct fs fs;
    struct fs_caller who = {1000u, 1000u};
    struct ext4_inode inode;
    uint32_t a = 0;
    uint32_t b = 0;
    uint32_t c = 0;
    uint32_t count = 0;

    CHECK_EQ(fresh_image(), 0);
    CHECK_EQ(fs_mount(&fs, img, false), 0);
    CHECK_EQ(fs_create(&fs, "/a", 0644u, &who, &a), 0);
    CHECK_EQ(fs_create(&fs, "/b", 0644u, &who, &b), 0);
    CHECK_EQ(fs_create(&fs, "/c", 0644u, &who, &c), 0);

    /* Each new orphan goes to the head; i_dtime links to the next one. */
    CHECK_EQ(jnl_begin(&fs), 0);
    CHECK_EQ(orphan_add(&fs, a), 0);
    CHECK_EQ(orphan_add(&fs, b), 0);
    CHECK_EQ(orphan_add(&fs, c), 0);
    CHECK_EQ_U32(le32(fs.sb.s_last_orphan), c);

    /* Remove the middle one: c must now link to a. */
    CHECK_EQ(orphan_del(&fs, b), 0);
    CHECK_EQ(inode_read(&fs, c, &inode), 0);
    CHECK_EQ_U32(le32(inode.i_dtime), a);
    CHECK_EQ(orphan_del(&fs, b), -ENOENT);
    CHECK_EQ(orphan_del(&fs, c), 0);
    CHECK_EQ(orphan_del(&fs, a), 0);
    CHECK_EQ_U32(le32(fs.sb.s_last_orphan), 0u);
    CHECK_EQ(jnl_commit(&fs), 0);

    /* Without a journal a non-empty list is left to e2fsck (in memory only here). */
    set_le32(&fs.sb.s_last_orphan, a);
    fs.jnl.loaded = false;
    CHECK_EQ(orphan_cleanup(&fs, &count), -EIO);
    CHECK_EQ_U32(count, 0u);
    fs.jnl.loaded = true;
    set_le32(&fs.sb.s_last_orphan, 0u);

    fs_unmount(&fs);
    CHECK(fsck_clean());
    unlink(img);
}

int main(void)
{
    RUN_TEST(test_unlink_while_open);
    RUN_TEST(test_cleanup_at_mount);
    RUN_TEST(test_list_order);
    TEST_SUMMARY();
}
