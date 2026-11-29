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

/*
 * Find the journal superblock in small.img: the first block that starts with
 * the JBD2 magic and has block type "superblock v2". Searching keeps the test
 * independent of where mkfs placed the journal.
 */
static void test_jbd2_small_img(void)
{
    FILE *fp = fopen("tests/images/small.img", "rb");
    journal_superblock_t jsb;
    long block = 0;
    long block_count = 0;
    int found = 0;

    CHECK(fp != NULL);
    if (fp == NULL) {
        return;
    }

    CHECK_EQ(fseek(fp, 0L, SEEK_END), 0);
    block_count = ftell(fp) / 4096L;

    for (block = 0; block < block_count; block++) {
        uint32_t magic = 0;
        uint32_t type = 0;

        if (fseek(fp, block * 4096L, SEEK_SET) != 0) {
            break;
        }
        if (fread(&jsb, sizeof(jsb), 1, fp) != 1) {
            break;
        }
        magic = be32(jsb.s_header.h_magic);
        type = be32(jsb.s_header.h_blocktype);
        if (magic == JBD2_MAGIC_NUMBER && type == JBD2_SUPERBLOCK_V2) {
            found = 1;
            break;
        }
    }
    fclose(fp);

    CHECK(found);
    if (!found) {
        return;
    }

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
