#include "inode.h"
#include "byteorder.h"
#include "check.h"
#include "fs.h"
#include "super.h"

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

int main(void)
{
    RUN_TEST(test_inode_helpers);
    RUN_TEST(test_inode_base_image);
    TEST_SUMMARY();
}
