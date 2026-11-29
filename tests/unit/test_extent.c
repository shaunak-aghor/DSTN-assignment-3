#include "extent.h"
#include "byteorder.h"
#include "check.h"
#include "csum.h"
#include "fs.h"
#include "inode.h"
#include "super.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_ext_unwritten_and_hole(void)
{
    struct fs fs;
    struct ext4_inode ino;
    struct ext4_extent_header *eh = NULL;
    struct ext4_extent *ext = NULL;
    uint64_t pblk = 999u;
    uint32_t len = 0u;

    memset(&fs, 0, sizeof(fs));
    fs.block_size = 4096u;
    fs.has_csum = false;

    memset(&ino, 0, sizeof(ino));
    set_le32(&ino.i_flags, EXT4_EXTENTS_FL);

    eh = (struct ext4_extent_header *)ino.i_block;
    set_le16(&eh->eh_magic, EXT4_EXTENT_MAGIC);
    set_le16(&eh->eh_entries, 2u);
    set_le16(&eh->eh_max, 4u);
    set_le16(&eh->eh_depth, 0u);

    ext = (struct ext4_extent *)((uint8_t *)ino.i_block + sizeof(*eh));
    /* Extent 0: logical 2..3 -> physical 100..101 */
    set_le32(&ext[0].ee_block, 2u);
    set_le16(&ext[0].ee_len, 2u);
    set_le32(&ext[0].ee_start_lo, 100u);

    /* Extent 1: logical 5..7 -> unwritten (32768 + 3) */
    set_le32(&ext[1].ee_block, 5u);
    set_le16(&ext[1].ee_len, 32768u + 3u);
    set_le32(&ext[1].ee_start_lo, 200u);

    /* Hole before first extent */
    CHECK_EQ(ext_map(&fs, 12u, &ino, 0u, &pblk, &len), 0);
    CHECK_EQ(pblk, (uint64_t)0u);

    /* Mapped extent */
    CHECK_EQ(ext_map(&fs, 12u, &ino, 2u, &pblk, &len), 0);
    CHECK_EQ(pblk, (uint64_t)100u);
    CHECK_EQ(len, 2u);

    CHECK_EQ(ext_map(&fs, 12u, &ino, 3u, &pblk, &len), 0);
    CHECK_EQ(pblk, (uint64_t)101u);
    CHECK_EQ(len, 1u);

    /* Hole between extents */
    CHECK_EQ(ext_map(&fs, 12u, &ino, 4u, &pblk, &len), 0);
    CHECK_EQ(pblk, (uint64_t)0u);

    /* Unwritten extent -> hole */
    CHECK_EQ(ext_map(&fs, 12u, &ino, 6u, &pblk, &len), 0);
    CHECK_EQ(pblk, (uint64_t)0u);
    CHECK_EQ(len, 2u);
}

static void test_ext_depth1_checksum(void)
{
    char img_path[64];
    int fd = -1;
    uint8_t blk[4096];
    struct fs fs;
    struct ext4_inode ino;
    struct ext4_extent_header *eh = NULL;
    struct ext4_extent_idx *idx = NULL;
    struct ext4_extent *ext = NULL;
    uint32_t ino_seed = 0;
    uint64_t pblk = 0;
    uint32_t len = 0;

    strcpy(img_path, "/tmp/test_ext_XXXXXX");
    fd = mkstemp(img_path);
    CHECK(fd >= 0);

    memset(&fs, 0, sizeof(fs));
    fs.block_size = 4096u;
    fs.has_csum = true;
    fs.fs_seed = 0x12345678u;

    memset(&ino, 0, sizeof(ino));
    set_le32(&ino.i_flags, EXT4_EXTENTS_FL);
    set_le32(&ino.i_generation, 7u);
    ino_seed = csum_inode_seed(fs.fs_seed, 12u, 7u);

    /* Root index pointing to leaf block 1 */
    eh = (struct ext4_extent_header *)ino.i_block;
    set_le16(&eh->eh_magic, EXT4_EXTENT_MAGIC);
    set_le16(&eh->eh_entries, 1u);
    set_le16(&eh->eh_max, 4u);
    set_le16(&eh->eh_depth, 1u);

    idx = (struct ext4_extent_idx *)((uint8_t *)ino.i_block + sizeof(*eh));
    set_le32(&idx[0].ei_block, 10u);
    set_le32(&idx[0].ei_leaf_lo, 1u);

    /* Build leaf block 1 */
    memset(blk, 0, sizeof(blk));
    eh = (struct ext4_extent_header *)blk;
    set_le16(&eh->eh_magic, EXT4_EXTENT_MAGIC);
    set_le16(&eh->eh_entries, 1u);
    set_le16(&eh->eh_max, 340u);
    set_le16(&eh->eh_depth, 0u);

    ext = (struct ext4_extent *)(blk + sizeof(*eh));
    set_le32(&ext[0].ee_block, 10u);
    set_le16(&ext[0].ee_len, 4u);
    set_le32(&ext[0].ee_start_lo, 500u);

    CHECK_EQ(csum_extblk_set(ino_seed, blk, sizeof(blk)), 0);

    /* Write block 0 (unused) and block 1 (leaf) */
    CHECK_EQ(lseek(fd, 4096, SEEK_SET), (off_t)4096);
    CHECK_EQ(write(fd, blk, sizeof(blk)), (ssize_t)sizeof(blk));
    close(fd);

    CHECK_EQ(bdev_open(&fs.dev, img_path, true), 0);
    CHECK_EQ(ext_map(&fs, 12u, &ino, 12u, &pblk, &len), 0);
    CHECK_EQ(pblk, (uint64_t)502u);
    CHECK_EQ(len, 2u);

    /* Corrupt leaf block checksum -> -EIO */
    blk[100] ^= 0x01u;
    CHECK_EQ(bdev_write(&fs.dev, 1u, blk), 0);
    CHECK_EQ(ext_map(&fs, 12u, &ino, 12u, &pblk, &len), -EIO);

    bdev_close(&fs.dev);
    unlink(img_path);
}

static void test_ext_debugfs_image(void)
{
    char tmp_img[64];
    char cmd[512];
    struct fs fs;
    struct ext4_inode root;
    uint64_t pblk = 0;
    uint32_t len = 0;

    if (access("tests/images/small.img", F_OK) != 0) {
        return;
    }

    strcpy(tmp_img, "/tmp/test_ext_img_XXXXXX");
    close(mkstemp(tmp_img));
    snprintf(cmd, sizeof(cmd), "cp tests/images/small.img %s", tmp_img);
    CHECK_EQ(system(cmd), 0);

    /* Write a 6-block non-zero file and punch blocks 1 and 3 to test sparse mapping. */
    snprintf(cmd, sizeof(cmd),
             "dd if=/dev/urandom bs=4096 count=6 status=none of=/tmp/test_ext_data.bin && "
             "debugfs -w -R 'write /tmp/test_ext_data.bin frag.bin' %s >/dev/null 2>&1 && "
             "debugfs -w -R 'punch frag.bin 1 1' %s >/dev/null 2>&1 && "
             "debugfs -w -R 'punch frag.bin 3 3' %s >/dev/null 2>&1",
             tmp_img, tmp_img, tmp_img);
    CHECK_EQ(system(cmd), 0);
    unlink("/tmp/test_ext_data.bin");

    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, tmp_img, false), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK_EQ(gdt_load(&fs), 0);
    /* frag.bin is the first regular file inode created after reserved inodes 1..11. */
    CHECK_EQ(inode_read(&fs, EXT4_GOOD_OLD_FIRST_INO + 1u, &root), 0);
    CHECK(inode_is_reg(&root));

    /* Blocks 0, 2, 4, 5 are mapped; blocks 1 and 3 were punched (holes). */
    CHECK_EQ(ext_map(&fs, EXT4_GOOD_OLD_FIRST_INO + 1u, &root, 0u, &pblk, &len), 0);
    CHECK(pblk != 0u);
    CHECK_EQ(ext_map(&fs, EXT4_GOOD_OLD_FIRST_INO + 1u, &root, 1u, &pblk, &len), 0);
    CHECK_EQ(pblk, (uint64_t)0u);
    CHECK_EQ(ext_map(&fs, EXT4_GOOD_OLD_FIRST_INO + 1u, &root, 2u, &pblk, &len), 0);
    CHECK(pblk != 0u);
    CHECK_EQ(ext_map(&fs, EXT4_GOOD_OLD_FIRST_INO + 1u, &root, 3u, &pblk, &len), 0);
    CHECK_EQ(pblk, (uint64_t)0u);
    CHECK_EQ(ext_map(&fs, EXT4_GOOD_OLD_FIRST_INO + 1u, &root, 4u, &pblk, &len), 0);
    CHECK(pblk != 0u);

    gdt_free(&fs);
    bdev_close(&fs.dev);
    unlink(tmp_img);
}

int main(void)
{
    RUN_TEST(test_ext_unwritten_and_hole);
    RUN_TEST(test_ext_depth1_checksum);
    RUN_TEST(test_ext_debugfs_image);
    TEST_SUMMARY();
}
