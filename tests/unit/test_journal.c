#include "alloc.h"
#include "bcache.h"
#include "blockdev.h"
#include "byteorder.h"
#include "check.h"
#include "crc32c.h"
#include "fs.h"
#include "journal.h"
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

    strcpy(img, "/tmp/test_journal_XXXXXX");
    fd = mkstemp(img);
    if (fd < 0) {
        return -1;
    }
    close(fd);
    snprintf(cmd, sizeof(cmd), "cp tests/images/base.img %s", img);
    return system(cmd);
}

static void test_block_list(void)
{
    struct bc_list list = {NULL, 0, 0};
    uint8_t a[16];
    uint8_t b[16];
    uint32_t i = 0;

    memset(a, 1, sizeof(a));
    memset(b, 2, sizeof(b));
    CHECK_EQ(bc_list_put(&list, 100, a, sizeof(a)), 0);
    CHECK_EQ(bc_list_put(&list, 200, a, sizeof(a)), 0);

    /* The same block again: the last version replaces the first (2.3). */
    CHECK_EQ(bc_list_put(&list, 100, b, sizeof(b)), 0);
    CHECK_EQ_U32(list.count, 2u);
    CHECK(bc_list_find(&list, 100) != NULL);
    CHECK_EQ(bc_list_find(&list, 100)->data[0], 2u);
    CHECK(bc_list_find(&list, 300) == NULL);

    /* Growing past the first capacity keeps every entry. */
    for (i = 0; i < 40u; i++) {
        CHECK_EQ(bc_list_put(&list, 1000u + i, a, sizeof(a)), 0);
    }
    CHECK_EQ_U32(list.count, 42u);
    CHECK(bc_list_find(&list, 1039) != NULL);
    bc_list_clear(&list);
    CHECK_EQ_U32(list.count, 0u);
}

static void test_blocks_needed(void)
{
    struct fs fs;

    memset(&fs, 0, sizeof(fs));
    fs.block_size = 4096;
    /* One descriptor holds 254 tags (2.3); plus one commit block. */
    CHECK_EQ_U32(jnl_blocks_needed(&fs, 1), 3u);
    CHECK_EQ_U32(jnl_blocks_needed(&fs, 254), 256u);
    CHECK_EQ_U32(jnl_blocks_needed(&fs, 255), 258u);
}

static void test_abort_commit_checkpoint(void)
{
    struct fs fs;
    uint8_t *block = malloc(4096);
    uint8_t *disk = malloc(4096);
    uint64_t free_before = 0;
    uint64_t blk = 0;
    uint32_t got = 0;
    uint64_t target = 20000;

    CHECK(block != NULL && disk != NULL);
    if (block == NULL || disk == NULL) {
        free(block);
        free(disk);
        return;
    }
    CHECK_EQ(fresh_image(), 0);
    CHECK_EQ(fs_mount(&fs, img, false), 0);
    CHECK(fs.jnl.loaded);
    free_before = sb_free_blocks_count(&fs.sb);

    /* Abort: the transaction's blocks and the in-memory counts are dropped. */
    CHECK_EQ(jnl_begin(&fs), 0);
    CHECK_EQ(balloc(&fs, target, 1, &blk, &got), 0);
    CHECK(sb_free_blocks_count(&fs.sb) == free_before - 1u);
    jnl_abort(&fs);
    CHECK(sb_free_blocks_count(&fs.sb) == free_before);
    CHECK_EQ(bc_read(&fs, gd_block_bitmap(&fs, 2), block), 0);
    CHECK_EQ(bdev_read(&fs.dev, gd_block_bitmap(&fs, 2), disk), 0);
    CHECK(memcmp(block, disk, 4096) == 0);

    /* Commit: reads see the new bitmap; the home block keeps the old one (2.4). */
    CHECK_EQ(jnl_begin(&fs), 0);
    CHECK_EQ(balloc(&fs, target, 1, &blk, &got), 0);
    target = blk;
    CHECK_EQ(jnl_commit(&fs), 0);
    CHECK(fs.jnl.checkpoint.count > 0u);
    CHECK_EQ(bc_read(&fs, gd_block_bitmap(&fs, 2), block), 0);
    CHECK_EQ(bdev_read(&fs.dev, gd_block_bitmap(&fs, 2), disk), 0);
    CHECK(target >= 16384u && target < 24576u);
    CHECK(memcmp(block, disk, 4096) != 0);
    CHECK(be32(fs.jnl.jsb.s_start) != 0u);

    /* Quarantine: the freed block is not given out again before the checkpoint. */
    CHECK_EQ(jnl_begin(&fs), 0);
    CHECK_EQ(bfree(&fs, blk, 1), 0);
    CHECK(jnl_is_quarantined(&fs, blk));
    CHECK_EQ(balloc(&fs, target, 1, &blk, &got), 0);
    CHECK(blk != target);
    CHECK_EQ(bfree(&fs, blk, 1), 0);
    CHECK_EQ(jnl_commit(&fs), 0);

    /* Checkpoint: home blocks written, log empty, quarantine empty. */
    CHECK_EQ(jnl_checkpoint(&fs), 0);
    CHECK_EQ_U32(fs.jnl.checkpoint.count, 0u);
    CHECK_EQ_U32(be32(fs.jnl.jsb.s_start), 0u);
    CHECK(!jnl_is_quarantined(&fs, target));
    CHECK_EQ(bdev_read(&fs.dev, gd_block_bitmap(&fs, 2), disk), 0);
    CHECK_EQ(bc_read(&fs, gd_block_bitmap(&fs, 2), block), 0);
    CHECK(memcmp(block, disk, 4096) == 0);

    /* A checkpoint inside an open transaction keeps that transaction's quarantine. */
    CHECK_EQ(jnl_begin(&fs), 0);
    CHECK_EQ(balloc(&fs, target, 1, &blk, &got), 0);
    CHECK_EQ(jnl_commit(&fs), 0);
    CHECK(!jnl_has_committed_quarantine(&fs));
    CHECK_EQ(jnl_begin(&fs), 0);
    CHECK_EQ(bfree(&fs, blk, 1), 0);
    CHECK(!jnl_has_committed_quarantine(&fs));
    CHECK_EQ(jnl_checkpoint(&fs), 0);
    CHECK(jnl_is_quarantined(&fs, blk));
    CHECK_EQ(jnl_commit(&fs), 0);
    CHECK(jnl_has_committed_quarantine(&fs));
    CHECK_EQ(jnl_checkpoint(&fs), 0);
    CHECK(!jnl_is_quarantined(&fs, blk));
    CHECK(!jnl_has_committed_quarantine(&fs));

    /* An aborted transaction's frees did not happen: no quarantine for them. */
    CHECK_EQ(jnl_begin(&fs), 0);
    CHECK_EQ(balloc(&fs, target, 1, &blk, &got), 0);
    CHECK_EQ(jnl_commit(&fs), 0);
    CHECK_EQ(jnl_begin(&fs), 0);
    CHECK_EQ(bfree(&fs, blk, 1), 0);
    CHECK(jnl_is_quarantined(&fs, blk));
    jnl_abort(&fs);
    CHECK(!jnl_is_quarantined(&fs, blk));
    CHECK_EQ(jnl_begin(&fs), 0);
    CHECK_EQ(bfree(&fs, blk, 1), 0);
    CHECK_EQ(jnl_commit(&fs), 0);
    CHECK_EQ(jnl_checkpoint(&fs), 0);

    /* After a failed log write: no new transaction, no checkpoint. */
    fs.jnl.failed = true;
    CHECK_EQ(jnl_begin(&fs), -EROFS);
    CHECK_EQ(jnl_checkpoint(&fs), -EIO);
    fs.jnl.failed = false;

    /* After the checkpoint the block can be reused. */
    CHECK_EQ(jnl_begin(&fs), 0);
    CHECK_EQ(balloc(&fs, target, 1, &blk, &got), 0);
    CHECK(blk == target);
    CHECK_EQ(bfree(&fs, blk, 1), 0);
    CHECK_EQ(jnl_commit(&fs), 0);

    fs_unmount(&fs);
    {
        char cmd[128];

        snprintf(cmd, sizeof(cmd), "e2fsck -fn %s >/dev/null 2>&1", img);
        CHECK_EQ(system(cmd), 0);
    }
    unlink(img);
    free(block);
    free(disk);
}

/* The journal superblock checksum: right after setting it, wrong after a change. */
static void test_jsb_checksum(void)
{
    journal_superblock_t jsb;
    uint32_t crc = 0;

    memset(&jsb, 0, sizeof(jsb));
    set_be32(&jsb.s_sequence, 42u);
    crc = crc32c(~0u, &jsb, sizeof(jsb));
    set_be32(&jsb.s_checksum, crc);
    CHECK(jnl_jsb_checksum_ok(&jsb));
    set_be32(&jsb.s_sequence, 43u);
    CHECK(!jnl_jsb_checksum_ok(&jsb));
}

int main(void)
{
    RUN_TEST(test_jsb_checksum);
    RUN_TEST(test_block_list);
    RUN_TEST(test_blocks_needed);
    RUN_TEST(test_abort_commit_checkpoint);
    TEST_SUMMARY();
}
