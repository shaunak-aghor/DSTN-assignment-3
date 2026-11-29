#include "alloc.h"
#include "blockdev.h"
#include "byteorder.h"
#include "check.h"
#include "ext4_disk.h"
#include "extent.h"
#include "fs.h"
#include "inode.h"
#include "super.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

static int fresh_image(void)
{
    char cmd[128];
    int fd = -1;

    strcpy(img, "/tmp/test_extw_XXXXXX");
    fd = mkstemp(img);
    if (fd < 0) {
        return -1;
    }
    close(fd);
    snprintf(cmd, sizeof(cmd), "cp tests/images/base.img %s", img);
    return system(cmd);
}

/* Give the file a name in the root directory with debugfs, then run e2fsck -fn. */
static bool link_and_fsck(uint32_t ino, const char *name)
{
    char cmd[256];

    snprintf(cmd, sizeof(cmd), "debugfs -w -R 'ln <%u> %s' %s >/dev/null 2>&1", ino, name, img);
    if (system(cmd) != 0) {
        return false;
    }
    snprintf(cmd, sizeof(cmd), "e2fsck -fn %s >/dev/null 2>&1", img);
    return system(cmd) == 0;
}

static bool fsck_clean(void)
{
    char cmd[128];

    snprintf(cmd, sizeof(cmd), "e2fsck -fn %s >/dev/null 2>&1", img);
    return system(cmd) == 0;
}

/* A new regular file inode with an empty extent tree and one link. */
static void new_file(struct fs *fs, uint32_t *ino, struct ext4_inode *inode)
{
    CHECK_EQ(ialloc(fs, EXT4_ROOT_INO, false, ino), 0);
    memset(inode, 0, sizeof(*inode));
    set_le16(&inode->i_mode, 0100644u);
    set_le16(&inode->i_links_count, 1u);
    set_le16(&inode->i_extra_isize, 32u);
    ext_init_root(inode);
}

static void set_size_blocks(struct ext4_inode *inode, uint32_t blocks)
{
    uint64_t size = (uint64_t)blocks * 4096u;

    set_le32(&inode->i_size_lo, (uint32_t)(size & 0xFFFFFFFFu));
    set_le32(&inode->i_size_high, (uint32_t)(size >> 32));
}

/* Allocate n blocks near goal and insert them as extent (lblk, n). Returns the start. */
static uint64_t add_extent(struct fs *fs, uint32_t ino, struct ext4_inode *inode,
                           uint32_t lblk, uint32_t n, uint64_t goal)
{
    uint64_t start = 0;
    uint32_t got = 0;

    CHECK_EQ(balloc(fs, goal, n, &start, &got), 0);
    CHECK_EQ_U32(got, n);
    CHECK_EQ(ext_insert(fs, ino, inode, lblk, n, start), 0);
    return start;
}

static uint64_t map(struct fs *fs, uint32_t ino, const struct ext4_inode *inode, uint32_t lblk)
{
    uint64_t pblk = 0;
    uint32_t len = 0;

    CHECK_EQ(ext_map(fs, ino, inode, lblk, &pblk, &len), 0);
    return pblk;
}

static uint16_t root_depth(const struct ext4_inode *inode)
{
    return le16_at((const uint8_t *)inode->i_block + 6);
}

static uint16_t root_entries(const struct ext4_inode *inode)
{
    return le16_at((const uint8_t *)inode->i_block + 2);
}

static void test_insert_merge_sort_grow(void)
{
    struct fs fs;
    struct ext4_inode inode;
    uint32_t ino = 0;
    uint64_t p = 0;
    uint64_t q = 0;
    uint64_t a = 0;
    uint64_t b = 0;
    uint64_t c = 0;
    uint64_t d = 0;

    CHECK_EQ(fresh_image(), 0);
    CHECK_EQ(open_fs(&fs), 0);
    if (fs.gd == NULL) {
        unlink(img);
        return;
    }
    new_file(&fs, &ino, &inode);

    /* Case 1: (0,3,p) then (3,2,p+3) merge into one extent of length 5. */
    p = add_extent(&fs, ino, &inode, 0, 3, 6000);
    q = add_extent(&fs, ino, &inode, 3, 2, p + 3);
    CHECK(q == p + 3);
    CHECK_EQ(root_entries(&inode), 1u);

    /* Case 2: sorted insert; 100 first, then 50 goes before it. */
    a = add_extent(&fs, ino, &inode, 100, 1, 7000);
    b = add_extent(&fs, ino, &inode, 50, 1, 7100);
    CHECK_EQ(root_entries(&inode), 3u);
    CHECK(map(&fs, ino, &inode, 50) == b);
    CHECK(map(&fs, ino, &inode, 100) == a);

    /* An overlapping extent is refused. */
    CHECK_EQ(ext_insert(&fs, ino, &inode, 4, 1, 7200), -EEXIST);

    /* Case 3: the 5th extent makes the tree depth 1 (root -> one leaf block). */
    c = add_extent(&fs, ino, &inode, 200, 1, 7300);
    CHECK_EQ(root_depth(&inode), 0u);
    d = add_extent(&fs, ino, &inode, 300, 1, 7400);
    CHECK_EQ(root_depth(&inode), 1u);
    CHECK_EQ(root_entries(&inode), 1u);

    /* Every block maps as before; holes stay holes. */
    CHECK(map(&fs, ino, &inode, 0) == p);
    CHECK(map(&fs, ino, &inode, 4) == p + 4);
    CHECK(map(&fs, ino, &inode, 5) == 0u);
    CHECK(map(&fs, ino, &inode, 200) == c);
    CHECK(map(&fs, ino, &inode, 300) == d);

    /* 9 data blocks + 1 leaf block = 10 blocks = 80 sectors. */
    CHECK_EQ_U32(le32(inode.i_blocks_lo), 80u);
    set_size_blocks(&inode, 301);
    CHECK_EQ(inode_write(&fs, ino, &inode), 0);
    close_fs(&fs);
    CHECK(link_and_fsck(ino, "grown"));

    /* Truncate to 60 blocks: 200 and 300 go, 4 extents are left -> depth 0 again. */
    CHECK_EQ(open_fs(&fs), 0);
    if (fs.gd == NULL) {
        unlink(img);
        return;
    }
    CHECK_EQ(inode_read(&fs, ino, &inode), 0);

    /* The grown tree as stored: a depth-1 root with one index, and 5 extents below. */
    CHECK_EQ(root_depth(&inode), 1u);
    CHECK_EQ(root_entries(&inode), 1u);
    CHECK(map(&fs, ino, &inode, 300) == d);
    CHECK_EQ(ext_remove_from(&fs, ino, &inode, 60), 0);
    CHECK_EQ(root_depth(&inode), 0u);
    CHECK_EQ(root_entries(&inode), 2u);
    CHECK(map(&fs, ino, &inode, 50) == b);
    CHECK(map(&fs, ino, &inode, 100) == 0u);

    /* Cut inside an extent: keep 2 of the 5 blocks of the first extent. */
    CHECK_EQ(ext_remove_from(&fs, ino, &inode, 2), 0);
    CHECK(map(&fs, ino, &inode, 1) == p + 1);
    CHECK(map(&fs, ino, &inode, 2) == 0u);
    CHECK_EQ_U32(le32(inode.i_blocks_lo), 16u);
    set_size_blocks(&inode, 2);
    CHECK_EQ(inode_write(&fs, ino, &inode), 0);
    close_fs(&fs);
    CHECK(fsck_clean());
    unlink(img);
}

static void test_split_and_empty(void)
{
    struct fs fs;
    struct ext4_inode inode;
    uint32_t ino = 0;
    uint64_t first = 0;
    uint64_t last = 0;
    uint64_t goal = 6000;
    uint32_t i = 0;

    CHECK_EQ(fresh_image(), 0);
    CHECK_EQ(open_fs(&fs), 0);
    if (fs.gd == NULL) {
        unlink(img);
        return;
    }
    new_file(&fs, &ino, &inode);

    /* 341 extents with logical gaps (no merge) fill a leaf of 340 and force a split. */
    for (i = 0; i < 341u; i++) {
        uint64_t p = add_extent(&fs, ino, &inode, 2u * i, 1, goal);

        if (i == 0u) {
            first = p;
        }
        last = p;
        goal = p + 1u;
    }
    CHECK_EQ(root_depth(&inode), 1u);
    CHECK_EQ(root_entries(&inode), 2u);
    CHECK(map(&fs, ino, &inode, 0) == first);
    CHECK(map(&fs, ino, &inode, 680) == last);
    CHECK(map(&fs, ino, &inode, 681) == 0u);

    /* The second leaf starts at logical 340: an extent [339, 341) may not cross into it. */
    CHECK_EQ(ext_insert(&fs, ino, &inode, 339, 2, 9000), -EEXIST);

    set_size_blocks(&inode, 681);
    CHECK_EQ(inode_write(&fs, ino, &inode), 0);
    close_fs(&fs);
    CHECK(link_and_fsck(ino, "split"));

    /* Remove everything: both leaves are freed and the root is empty again. */
    CHECK_EQ(open_fs(&fs), 0);
    CHECK_EQ(inode_read(&fs, ino, &inode), 0);
    CHECK_EQ(ext_remove_from(&fs, ino, &inode, 0), 0);
    CHECK_EQ(root_depth(&inode), 0u);
    CHECK_EQ(root_entries(&inode), 0u);
    CHECK_EQ_U32(le32(inode.i_blocks_lo), 0u);
    set_size_blocks(&inode, 0);
    CHECK_EQ(inode_write(&fs, ino, &inode), 0);
    close_fs(&fs);
    CHECK(fsck_clean());
    unlink(img);
}

static void test_insert_rules(void)
{
    struct fs fs;
    struct ext4_inode inode;
    uint8_t *root = NULL;
    uint32_t ino = 0;

    CHECK_EQ(fresh_image(), 0);
    CHECK_EQ(open_fs(&fs), 0);
    if (fs.gd == NULL) {
        unlink(img);
        return;
    }
    new_file(&fs, &ino, &inode);
    root = (uint8_t *)inode.i_block;

    /* [0,2) and [4,6) exist: [2,5) continues the first physically but overlaps [4,6). */
    CHECK_EQ(ext_insert(&fs, ino, &inode, 0, 2, 7000), 0);
    CHECK_EQ(ext_insert(&fs, ino, &inode, 4, 2, 7100), 0);
    CHECK_EQ(ext_insert(&fs, ino, &inode, 2, 3, 7002), -EEXIST);
    CHECK_EQ(ext_insert(&fs, ino, &inode, 2, 2, 7002), 0);
    CHECK_EQ(root_entries(&inode), 2u);

    /* The exclusive end must fit in 32 bits; the length is 1..32768. */
    CHECK_EQ(ext_insert(&fs, ino, &inode, 0xFFFFFFFFu, 2, 7200), -EINVAL);
    CHECK_EQ(ext_insert(&fs, ino, &inode, 0xFFFFFFFFu, 1, 7200), 0);
    CHECK_EQ(ext_insert(&fs, ino, &inode, 100, 0, 7300), -EINVAL);
    CHECK_EQ(ext_insert(&fs, ino, &inode, 100, 32769, 7300), -EINVAL);

    /* An unwritten extent (ee_len = 32768 + 4) is not merged with. */
    ext_init_root(&inode);
    set_le16(root + 2, 1u);
    set_le32(root + 12, 0u);
    set_le16(root + 16, (uint16_t)(32768u + 4u));
    set_le16(root + 18, 0u);
    set_le32(root + 20, 8000u);
    CHECK_EQ(ext_insert(&fs, ino, &inode, 4, 1, 8004), 0);
    CHECK_EQ(root_entries(&inode), 2u);
    CHECK_EQ(ext_insert(&fs, ino, &inode, 3, 1, 9000), -EEXIST);

    /* A corrupt root (more entries than eh_max) is refused, not walked. */
    set_le16(root + 2, 9u);
    CHECK_EQ(ext_insert(&fs, ino, &inode, 50, 1, 9100), -EIO);

    close_fs(&fs);
    unlink(img);
}

int main(void)
{
    RUN_TEST(test_insert_merge_sort_grow);
    RUN_TEST(test_split_and_empty);
    RUN_TEST(test_insert_rules);
    TEST_SUMMARY();
}
