#include "super.h"
#include "byteorder.h"
#include "check.h"
#include "fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_group_has_super(void)
{
    CHECK(group_has_super(0u));
    CHECK(group_has_super(1u));
    CHECK(!group_has_super(2u));
    CHECK(group_has_super(3u));
    CHECK(!group_has_super(4u));
    CHECK(group_has_super(5u));
    CHECK(!group_has_super(6u));
    CHECK(group_has_super(7u));
    CHECK(!group_has_super(8u));
    CHECK(group_has_super(9u));
    CHECK(group_has_super(25u));
    CHECK(group_has_super(27u));
    CHECK(group_has_super(49u));
    CHECK(!group_has_super(15u));
}

static void test_gdt_base_image(void)
{
    struct fs fs;
    const struct ext4_group_desc *gd = NULL;
    uint32_t expected_bmap[4] = {2u, 8194u, 16384u, 24578u};
    uint32_t expected_imap[4] = {3u, 8195u, 16385u, 24579u};
    uint32_t expected_itab[4] = {4u, 8196u, 16386u, 24580u};
    uint16_t expected_free_b[4] = {7671u, 7676u, 3582u, 7676u};
    uint16_t expected_free_i[4] = {8181u, 8192u, 8192u, 8192u};
    uint32_t g = 0;

    /* make test creates the images first; a missing image is a failure. */
    CHECK(access("tests/images/base.img", F_OK) == 0);
    if (access("tests/images/base.img", F_OK) != 0) {
        return;
    }

    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, "tests/images/base.img", false), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK_EQ(gdt_load(&fs), 0);
    CHECK_EQ(fs.n_groups, 4u);

    for (g = 0u; g < 4u; g++) {
        gd = gd_get(&fs, g);
        CHECK(gd != NULL);
        CHECK_EQ(group_first_block(&fs, g), g * 8192u);
        CHECK_EQ(gd_block_bitmap(&fs, g), expected_bmap[g]);
        CHECK_EQ(gd_inode_bitmap(&fs, g), expected_imap[g]);
        CHECK_EQ(gd_inode_table(&fs, g), expected_itab[g]);
        CHECK_EQ(le16(gd->bg_free_blocks_count_lo), expected_free_b[g]);
        CHECK_EQ(le16(gd->bg_free_inodes_count_lo), expected_free_i[g]);
    }

    CHECK(gd_get(&fs, 4u) == NULL);

    gdt_free(&fs);
    bdev_close(&fs.dev);
}

/* A descriptor that points outside the file system is refused (checksums off). */
static void test_gdt_bad_location(void)
{
    char path[64];
    char cmd[512];
    struct fs fs;
    int fd = -1;

    strcpy(path, "/tmp/test_gdt_bad_XXXXXX");
    fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    close(fd);
    snprintf(cmd, sizeof(cmd),
             "cp tests/images/base.img %s && "
             "debugfs -w -R 'feature -metadata_csum' %s >/dev/null 2>&1 && "
             "debugfs -w -R 'set_bg 0 inode_table 4294967290' %s >/dev/null 2>&1",
             path, path, path);
    CHECK_EQ(system(cmd), 0);

    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, path, false), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK(!fs.has_csum);
    CHECK_EQ(gdt_load(&fs), -EIO);
    bdev_close(&fs.dev);
    unlink(path);
}

int main(void)
{
    RUN_TEST(test_group_has_super);
    RUN_TEST(test_gdt_base_image);
    RUN_TEST(test_gdt_bad_location);
    TEST_SUMMARY();
}
