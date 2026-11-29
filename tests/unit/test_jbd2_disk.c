#include "jbd2_disk.h"
#include "byteorder.h"
#include "check.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

static void test_jbd2_layout(void)
{
    CHECK_EQ(offsetof(journal_superblock_t, s_blocksize), (size_t)0x0Cu);
    CHECK_EQ(offsetof(journal_superblock_t, s_maxlen), (size_t)0x10u);
    CHECK_EQ(offsetof(journal_superblock_t, s_first), (size_t)0x14u);
    CHECK_EQ(offsetof(journal_superblock_t, s_sequence), (size_t)0x18u);
    CHECK_EQ(offsetof(journal_superblock_t, s_start), (size_t)0x1Cu);
    CHECK_EQ(offsetof(journal_superblock_t, s_feature_incompat), (size_t)0x28u);
    CHECK_EQ(offsetof(journal_superblock_t, s_uuid), (size_t)0x30u);
    CHECK_EQ(offsetof(journal_superblock_t, s_checksum), (size_t)0xFCu);
    CHECK_EQ(offsetof(struct commit_header, h_chksum), (size_t)0x10u);
    CHECK_EQ(offsetof(struct commit_header, h_commit_sec), (size_t)0x30u);
    CHECK_EQ(offsetof(struct commit_header, h_commit_nsec), (size_t)0x38u);
}

static void test_jbd2_superblock_parse(void)
{
    /* First 32 bytes of journal block 0 from small.img (presentation 2.3). */
    const uint8_t sample[32] = {
        0xC0, 0x3B, 0x39, 0x98,
        0x00, 0x00, 0x00, 0x04,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x10, 0x00,
        0x00, 0x00, 0x04, 0x00,
        0x00, 0x00, 0x00, 0x01,
        0x00, 0x00, 0x00, 0x01,
        0x00, 0x00, 0x00, 0x00,
    };
    journal_superblock_t jsb;

    memset(&jsb, 0, sizeof(jsb));
    memcpy(&jsb, sample, sizeof(sample));

    CHECK_EQ(be32(jsb.s_header.h_magic), JBD2_MAGIC_NUMBER);
    CHECK_EQ(be32(jsb.s_header.h_blocktype), JBD2_SUPERBLOCK_V2);
    CHECK_EQ(be32(jsb.s_header.h_sequence), 0u);
    CHECK_EQ(be32(jsb.s_blocksize), 4096u);
    CHECK_EQ(be32(jsb.s_maxlen), 1024u);
    CHECK_EQ(be32(jsb.s_first), 1u);
    CHECK_EQ(be32(jsb.s_sequence), 1u);
    CHECK_EQ(be32(jsb.s_start), 0u);
}

static void test_jbd2_small_img(void)
{
    FILE *fp = fopen("tests/images/small.img", "rb");
    journal_superblock_t jsb;

    if (fp == NULL) {
        return;
    }

    /* Journal inode 8 starts at block 521 in small.img (4096-byte blocks). */
    CHECK_EQ(fseek(fp, 521L * 4096L, SEEK_SET), 0);
    CHECK_EQ(fread(&jsb, sizeof(jsb), 1, fp), (size_t)1);
    fclose(fp);

    CHECK_EQ(be32(jsb.s_header.h_magic), JBD2_MAGIC_NUMBER);
    CHECK_EQ(be32(jsb.s_header.h_blocktype), JBD2_SUPERBLOCK_V2);
    CHECK_EQ(be32(jsb.s_blocksize), 4096u);
    CHECK_EQ(be32(jsb.s_maxlen), 1024u);
    CHECK_EQ(be32(jsb.s_first), 1u);
    CHECK_EQ(be32(jsb.s_start), 0u);
}

int main(void)
{
    RUN_TEST(test_jbd2_layout);
    RUN_TEST(test_jbd2_superblock_parse);
    RUN_TEST(test_jbd2_small_img);
    TEST_SUMMARY();
}
