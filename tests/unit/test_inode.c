#include "inode.h"
#include "byteorder.h"
#include "check.h"
#include "fs.h"
#include "super.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_inode_helpers(void)
{
    struct ext4_inode ino;

    memset(&ino, 0, sizeof(ino));
    set_le16(&ino.i_mode, 0100644u);
    set_le32(&ino.i_size_lo, 0x12345678u);
    set_le32(&ino.i_size_high, 0x00000002u);
    set_le32(&ino.i_flags, EXT4_EXTENTS_FL);

    CHECK(inode_is_reg(&ino));
    CHECK(!inode_is_dir(&ino));
    CHECK(!inode_is_symlink(&ino));
    CHECK(inode_uses_extents(&ino));
    CHECK_EQ(inode_size(&ino), (uint64_t)0x0000000212345678ULL);

    set_le16(&ino.i_mode, 0120777u);
    CHECK(inode_is_symlink(&ino));
    CHECK(!inode_is_reg(&ino));
}

static void test_inode_base_image(void)
{
    struct fs fs;
    struct ext4_inode root;
    struct ext4_inode lpf;
    struct ext4_inode bad;

    /* make test creates the images first; a missing image is a failure. */
    CHECK(access("tests/images/base.img", F_OK) == 0);
    if (access("tests/images/base.img", F_OK) != 0) {
        return;
    }

    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, "tests/images/base.img", false), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK_EQ(gdt_load(&fs), 0);

    /* Inode 2: root directory with 3 links, size 4096, extents enabled. */
    CHECK_EQ(inode_read(&fs, EXT4_ROOT_INO, &root), 0);
    CHECK(inode_is_dir(&root));
    CHECK(!inode_is_reg(&root));
    CHECK(!inode_is_symlink(&root));
    CHECK(inode_uses_extents(&root));
    CHECK(le16(root.i_links_count) >= 3u);
    CHECK_EQ(inode_size(&root), (uint64_t)4096u);

    /* Inode 11: lost+found directory with 2 links, size 16384, extents enabled. */
    CHECK_EQ(inode_read(&fs, EXT4_GOOD_OLD_FIRST_INO, &lpf), 0);
    CHECK(inode_is_dir(&lpf));
    CHECK(inode_uses_extents(&lpf));
    CHECK_EQ(le16(lpf.i_links_count), (uint16_t)2u);
    CHECK_EQ(inode_size(&lpf), (uint64_t)16384u);

    /* Out-of-range inode numbers are rejected. */
    CHECK_EQ(inode_read(&fs, 0u, &bad), -EINVAL);
    CHECK_EQ(inode_read(&fs, le32(fs.sb.s_inodes_count) + 1u, &bad), -EINVAL);

    gdt_free(&fs);
    bdev_close(&fs.dev);
}

/* Run a shell command and read one unsigned number from its output. */
static int read_number_from_command(const char *cmd, unsigned long *out)
{
    FILE *pipe = popen(cmd, "r");
    unsigned long value = 0;
    int matched = 0;

    if (pipe == NULL) {
        return -1;
    }
    matched = fscanf(pipe, "%lu", &value);
    pclose(pipe);
    if (matched != 1) {
        return -1;
    }
    *out = value;
    return 0;
}

static void test_inode_write(void)
{
    char img[64];
    char cmd[256];
    struct fs fs;
    struct ext4_inode before;
    struct ext4_inode changed;
    struct ext4_inode after;
    struct ext4_inode neighbour_before;
    struct ext4_inode neighbour_after;
    unsigned long mtime = 0;
    int fd = -1;

    strcpy(img, "/tmp/test_inode_w_XXXXXX");
    fd = mkstemp(img);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    close(fd);
    snprintf(cmd, sizeof(cmd), "cp tests/images/base.img %s", img);
    CHECK_EQ(system(cmd), 0);

    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, img, true), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK_EQ(gdt_load(&fs), 0);

    /* Change i_mtime of the root directory; inode 1 shares its table block. */
    CHECK_EQ(inode_read(&fs, EXT4_ROOT_INO, &before), 0);
    CHECK_EQ(inode_read(&fs, 1u, &neighbour_before), 0);
    changed = before;
    set_le32(&changed.i_mtime, 1700000000u);
    CHECK_EQ(inode_write(&fs, EXT4_ROOT_INO, &changed), 0);

    /* The caller's copy is unchanged; the stored copy has a valid checksum. */
    CHECK(memcmp(&changed.i_checksum_lo, &before.i_checksum_lo, 2) == 0);
    CHECK_EQ(inode_read(&fs, EXT4_ROOT_INO, &after), 0);
    CHECK_EQ_U32(le32(after.i_mtime), 1700000000u);
    CHECK_EQ(inode_read(&fs, 1u, &neighbour_after), 0);
    CHECK(memcmp(&neighbour_before, &neighbour_after, sizeof(neighbour_after)) == 0);

    /* Writing to an invalid inode number fails without touching the image. */
    CHECK_EQ(inode_write(&fs, 0u, &changed), -EINVAL);

    gdt_free(&fs);
    bdev_close(&fs.dev);

    /* debugfs sees the new value and e2fsck finds nothing wrong. */
    snprintf(cmd, sizeof(cmd),
             "debugfs -R 'stat <2>' %s 2>/dev/null | sed -n 's/^ mtime: 0x\\([0-9a-f]*\\).*/\\1/p' "
             "| xargs -I{} printf '%%d\\n' 0x{}",
             img);
    CHECK_EQ(read_number_from_command(cmd, &mtime), 0);
    CHECK_EQ(mtime, 1700000000ul);
    snprintf(cmd, sizeof(cmd), "e2fsck -fn %s >/dev/null 2>&1", img);
    CHECK_EQ(system(cmd), 0);

    /* A read-only filesystem refuses the write. */
    memset(&fs, 0, sizeof(fs));
    fs.readonly = true;
    CHECK_EQ(bdev_open(&fs.dev, img, false), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK_EQ(gdt_load(&fs), 0);
    CHECK_EQ(inode_write(&fs, EXT4_ROOT_INO, &changed), -EROFS);
    gdt_free(&fs);
    bdev_close(&fs.dev);

    unlink(img);
}

int main(void)
{
    RUN_TEST(test_inode_helpers);
    RUN_TEST(test_inode_base_image);
    RUN_TEST(test_inode_write);
    TEST_SUMMARY();
}
