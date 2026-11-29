#include "csum.h"
#include "byteorder.h"
#include "check.h"
#include "crc32c.h"

#include <stdio.h>
#include <string.h>

static void test_csum_roundtrip_and_flip(void)
{
    struct ext4_super_block sb;
    struct ext4_group_desc gd;
    struct ext4_inode ino;
    uint8_t bmap[1024];
    uint8_t imap[1024];
    uint8_t dirblk[4096];
    uint8_t extblk[4096];
    struct ext4_extent_header *eh = NULL;
    uint32_t fs_seed = 0;
    uint32_t ino_seed = 0;

    memset(&sb, 0, sizeof(sb));
    set_le16(&sb.s_magic, EXT4_SUPER_MAGIC);
    sb.s_uuid[0] = 0x11u;
    sb.s_uuid[15] = 0x22u;
    csum_sb_set(&sb);
    CHECK(csum_sb_verify(&sb));
    sb.s_uuid[0] ^= 0x01u;
    CHECK(!csum_sb_verify(&sb));
    sb.s_uuid[0] ^= 0x01u;

    fs_seed = csum_fs_seed(sb.s_uuid);

    memset(&gd, 0, sizeof(gd));
    set_le32(&gd.bg_block_bitmap_lo, 5u);
    set_le32(&gd.bg_inode_bitmap_lo, 6u);
    set_le32(&gd.bg_inode_table_lo, 7u);
    csum_gd_set(fs_seed, 0u, &gd);
    CHECK(csum_gd_verify(fs_seed, 0u, &gd));
    gd.bg_free_blocks_count_lo ^= 1u;
    CHECK(!csum_gd_verify(fs_seed, 0u, &gd));
    gd.bg_free_blocks_count_lo ^= 1u;

    memset(bmap, 0xAA, sizeof(bmap));
    csum_block_bitmap_set(fs_seed, bmap, sizeof(bmap), &gd);
    CHECK(csum_block_bitmap_verify(fs_seed, bmap, sizeof(bmap), &gd));
    bmap[10] ^= 0x01u;
    CHECK(!csum_block_bitmap_verify(fs_seed, bmap, sizeof(bmap), &gd));

    memset(imap, 0x55, sizeof(imap));
    csum_inode_bitmap_set(fs_seed, imap, sizeof(imap), &gd);
    CHECK(csum_inode_bitmap_verify(fs_seed, imap, sizeof(imap), &gd));
    imap[20] ^= 0x01u;
    CHECK(!csum_inode_bitmap_verify(fs_seed, imap, sizeof(imap), &gd));

    memset(&ino, 0, sizeof(ino));
    set_le16(&ino.i_mode, 0100644u);
    set_le32(&ino.i_generation, 42u);
    set_le16(&ino.i_extra_isize, 32u);
    csum_inode_set(fs_seed, 12u, &ino);
    CHECK(csum_inode_verify(fs_seed, 12u, &ino));
    ino.i_size_lo ^= 1u;
    CHECK(!csum_inode_verify(fs_seed, 12u, &ino));

    ino_seed = csum_inode_seed(fs_seed, 12u, 42u);

    memset(dirblk, 0, sizeof(dirblk));
    CHECK_EQ(csum_dirblk_set(ino_seed, dirblk, sizeof(dirblk)), 0);
    CHECK(csum_dirblk_verify(ino_seed, dirblk, sizeof(dirblk)));
    dirblk[0] ^= 0x01u;
    CHECK(!csum_dirblk_verify(ino_seed, dirblk, sizeof(dirblk)));

    memset(extblk, 0, sizeof(extblk));
    eh = (struct ext4_extent_header *)extblk;
    set_le16(&eh->eh_magic, EXT4_EXTENT_MAGIC);
    set_le16(&eh->eh_max, 340u);
    CHECK_EQ(csum_extblk_set(ino_seed, extblk, sizeof(extblk)), 0);
    CHECK(csum_extblk_verify(ino_seed, extblk, sizeof(extblk)));
    extblk[16] ^= 0x01u;
    CHECK(!csum_extblk_verify(ino_seed, extblk, sizeof(extblk)));
}

static void test_csum_mkfs_image(void)
{
    FILE *fp = fopen("tests/images/small.img", "rb");
    struct ext4_super_block sb;
    struct ext4_group_desc gd;
    uint8_t bmap[4096];
    uint8_t imap[4096];
    uint8_t itab_blk[4096];
    uint8_t dirblk[4096];
    struct ext4_inode root_ino;
    struct ext4_extent_header *eh = NULL;
    struct ext4_extent *ext = NULL;
    uint32_t fs_seed = 0;
    uint32_t root_seed = 0;
    uint32_t bpg = 0;
    uint32_t ipg = 0;
    uint32_t bmap_blk = 0;
    uint32_t imap_blk = 0;
    uint32_t itab_start = 0;
    uint32_t dir_blk = 0;

    if (fp == NULL) {
        return;
    }

    CHECK_EQ(fseek(fp, 1024L, SEEK_SET), 0);
    CHECK_EQ(fread(&sb, sizeof(sb), 1, fp), (size_t)1);
    CHECK(csum_sb_verify(&sb));
    sb.s_blocks_count_lo ^= 1u;
    CHECK(!csum_sb_verify(&sb));
    sb.s_blocks_count_lo ^= 1u;

    fs_seed = csum_fs_seed(sb.s_uuid);
    bpg = le32(sb.s_blocks_per_group);
    ipg = le32(sb.s_inodes_per_group);

    /* Group descriptor table starts at block 1 when block size is 4096. */
    CHECK_EQ(fseek(fp, 4096L, SEEK_SET), 0);
    CHECK_EQ(fread(&gd, sizeof(gd), 1, fp), (size_t)1);
    CHECK(csum_gd_verify(fs_seed, 0u, &gd));
    gd.bg_free_inodes_count_lo ^= 1u;
    CHECK(!csum_gd_verify(fs_seed, 0u, &gd));
    gd.bg_free_inodes_count_lo ^= 1u;

    bmap_blk = le32(gd.bg_block_bitmap_lo);
    CHECK_EQ(fseek(fp, (long)bmap_blk * 4096L, SEEK_SET), 0);
    CHECK_EQ(fread(bmap, sizeof(bmap), 1, fp), (size_t)1);
    CHECK(csum_block_bitmap_verify(fs_seed, bmap, bpg / 8u, &gd));
    bmap[0] ^= 0x01u;
    CHECK(!csum_block_bitmap_verify(fs_seed, bmap, bpg / 8u, &gd));

    imap_blk = le32(gd.bg_inode_bitmap_lo);
    CHECK_EQ(fseek(fp, (long)imap_blk * 4096L, SEEK_SET), 0);
    CHECK_EQ(fread(imap, sizeof(imap), 1, fp), (size_t)1);
    CHECK(csum_inode_bitmap_verify(fs_seed, imap, ipg / 8u, &gd));
    imap[0] ^= 0x01u;
    CHECK(!csum_inode_bitmap_verify(fs_seed, imap, ipg / 8u, &gd));

    /* Root inode is inode 2 -> index 1 in the inode table. */
    itab_start = le32(gd.bg_inode_table_lo);
    CHECK_EQ(fseek(fp, (long)itab_start * 4096L, SEEK_SET), 0);
    CHECK_EQ(fread(itab_blk, sizeof(itab_blk), 1, fp), (size_t)1);
    memcpy(&root_ino, itab_blk + 256u, sizeof(root_ino));
    CHECK(csum_inode_verify(fs_seed, EXT4_ROOT_INO, &root_ino));
    root_ino.i_mode ^= 1u;
    CHECK(!csum_inode_verify(fs_seed, EXT4_ROOT_INO, &root_ino));
    root_ino.i_mode ^= 1u;

    /* Root directory data block from its first extent. */
    eh = (struct ext4_extent_header *)root_ino.i_block;
    CHECK_EQ(le16(eh->eh_magic), EXT4_EXTENT_MAGIC);
    ext = (struct ext4_extent *)(root_ino.i_block + 3u);
    dir_blk = le32(ext->ee_start_lo);

    CHECK_EQ(fseek(fp, (long)dir_blk * 4096L, SEEK_SET), 0);
    CHECK_EQ(fread(dirblk, sizeof(dirblk), 1, fp), (size_t)1);
    root_seed = csum_inode_seed(fs_seed, EXT4_ROOT_INO, le32(root_ino.i_generation));
    CHECK(csum_dirblk_verify(root_seed, dirblk, sizeof(dirblk)));
    dirblk[0] ^= 0x01u;
    CHECK(!csum_dirblk_verify(root_seed, dirblk, sizeof(dirblk)));

    fclose(fp);
}

static void test_csum_inode_low_only(void)
{
    uint8_t uuid[16] = {0x33u, 0x44u};
    uint8_t ino_le[8];
    uint32_t fs_seed = csum_fs_seed(uuid);
    uint32_t seed = 0;
    struct ext4_inode ino;
    uint32_t raw_crc = 0;
    uint16_t expected_lo = 0;

    memset(&ino, 0, sizeof(ino));
    set_le16(&ino.i_mode, 0100644u);
    set_le32(&ino.i_generation, 99u);
    /* i_extra_isize = 0 means i_checksum_hi is absent; sentinel bytes must be preserved. */
    set_le16(&ino.i_extra_isize, 0u);
    set_le16(&ino.i_checksum_hi, 0xCAFEu);

    /* Independently compute low-16-bit checksum using crc32c directly. */
    set_le32(ino_le, 15u);
    set_le32(ino_le + 4, 99u);
    seed = crc32c(fs_seed, ino_le, sizeof(ino_le));
    raw_crc = crc32c(seed, &ino, sizeof(ino));
    expected_lo = (uint16_t)(raw_crc & 0xFFFFu);

    set_le16(&ino.i_checksum_lo, expected_lo);
    CHECK(csum_inode_verify(fs_seed, 15u, &ino));

    /* Setter produces the same low 16 bits and preserves the high-field offset bytes. */
    set_le16(&ino.i_checksum_lo, 0u);
    csum_inode_set(fs_seed, 15u, &ino);
    CHECK_EQ(le16(ino.i_checksum_lo), expected_lo);
    CHECK_EQ(le16(ino.i_checksum_hi), (uint16_t)0xCAFEu);

    /* Modifying i_checksum_lo or the bytes at i_checksum_hi fails verification. */
    ino.i_checksum_lo ^= 1u;
    CHECK(!csum_inode_verify(fs_seed, 15u, &ino));
    ino.i_checksum_lo ^= 1u;
    ino.i_checksum_hi ^= 1u;
    CHECK(!csum_inode_verify(fs_seed, 15u, &ino));
}

int main(void)
{
    RUN_TEST(test_csum_roundtrip_and_flip);
    RUN_TEST(test_csum_inode_low_only);
    RUN_TEST(test_csum_mkfs_image);
    TEST_SUMMARY();
}
