#include "alloc.h"
#include "blockdev.h"
#include "byteorder.h"
#include "check.h"
#include "ext4_disk.h"
#include "extent.h"
#include "file.h"
#include "fs.h"
#include "inode.h"
#include "super.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SHADOW_SIZE (2u * 1024u * 1024u)

static char img[64];
static uint8_t shadow[SHADOW_SIZE];
static uint64_t shadow_size = 0;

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

/* Apply a write to the expected content. */
static void shadow_write(const uint8_t *data, size_t size, uint64_t off)
{
    memcpy(shadow + off, data, size);
    if (off + size > shadow_size) {
        shadow_size = off + size;
    }
}

/* Apply a truncate to the expected content: bytes after the end read as zeros. */
static void shadow_truncate(uint64_t size)
{
    if (size < shadow_size) {
        memset(shadow + size, 0, (size_t)(shadow_size - size));
    }
    shadow_size = size;
}

/* file_read of the whole file must equal the expected content. */
static void check_content(struct fs *fs, uint32_t ino)
{
    static uint8_t got[SHADOW_SIZE];
    ssize_t n = file_read(fs, ino, got, sizeof(got), 0);

    CHECK_EQ(n, (ssize_t)shadow_size);
    if (n == (ssize_t)shadow_size) {
        CHECK(memcmp(got, shadow, (size_t)shadow_size) == 0);
    }
}

static void do_write(struct fs *fs, uint32_t ino, const uint8_t *data, size_t size, uint64_t off)
{
    CHECK_EQ(file_write(fs, ino, data, size, off), (ssize_t)size);
    shadow_write(data, size, off);
    check_content(fs, ino);
}

/* Close the image, require e2fsck -fn to be clean, and open it again (M2 gate). */
static void fsck_between_steps(struct fs *fs)
{
    char cmd[160];
    int rc = 0;

    close_fs(fs);
    snprintf(cmd, sizeof(cmd), "e2fsck -fn %s >/dev/null 2>&1", img);
    CHECK_EQ(system(cmd), 0);
    rc = open_fs(fs);
    CHECK_EQ(rc, 0);
}

static void do_truncate(struct fs *fs, uint32_t ino, uint64_t size)
{
    CHECK_EQ(file_truncate(fs, ino, size), 0);
    shadow_truncate(size);
    check_content(fs, ino);
}

static void test_write_and_truncate(void)
{
    char cmd[256];
    struct fs fs;
    struct ext4_inode inode;
    uint8_t data[10000];
    uint32_t ino = 0;
    int fd = -1;
    uint32_t i = 0;

    strcpy(img, "/tmp/test_fwrite_XXXXXX");
    fd = mkstemp(img);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    close(fd);
    snprintf(cmd, sizeof(cmd), "cp tests/images/base.img %s", img);
    CHECK_EQ(system(cmd), 0);

    for (i = 0; i < sizeof(data); i++) {
        data[i] = (uint8_t)(i * 7u + 3u);
    }

    CHECK_EQ(open_fs(&fs), 0);
    CHECK_EQ(ialloc(&fs, EXT4_ROOT_INO, false, &ino), 0);
    memset(&inode, 0, sizeof(inode));
    set_le16(&inode.i_mode, 0100644u);
    set_le16(&inode.i_links_count, 1u);
    set_le16(&inode.i_extra_isize, 32u);
    ext_init_root(&inode);
    CHECK_EQ(inode_write(&fs, ino, &inode), 0);

    /* Give the inode a name now, so e2fsck can run between the steps. */
    close_fs(&fs);
    snprintf(cmd, sizeof(cmd), "debugfs -w -R 'ln <%u> f' %s >/dev/null 2>&1", ino, img);
    CHECK_EQ(system(cmd), 0);
    CHECK_EQ(open_fs(&fs), 0);

    /* A small first write: one new block, the rest of it stays zero. */
    do_write(&fs, ino, (const uint8_t *)"hello", 5, 0);

    /* Append across several blocks: the blocks continue the same extent. */
    do_write(&fs, ino, data, sizeof(data), 5);
    CHECK_EQ(inode_read(&fs, ino, &inode), 0);
    CHECK_EQ(le16_at((const uint8_t *)inode.i_block + 2), 1u);

    fsck_between_steps(&fs);

    /* A write past the end leaves a hole between. */
    do_write(&fs, ino, data, 100, 1024u * 1024u);

    fsck_between_steps(&fs);

    /* Overwrite across a block boundary keeps the old bytes around it. */
    do_write(&fs, ino, (const uint8_t *)"XXXXXXXXXXXXXXXXXXXX", 20, 4090);

    /* Shrink into the middle of a block, then grow: the tail reads as zeros. */
    do_truncate(&fs, ino, 5000);
    fsck_between_steps(&fs);
    do_truncate(&fs, ino, 8192);
    do_truncate(&fs, ino, 0);
    do_write(&fs, ino, data, 3000, 100);

    /* Directories are not written this way. */
    CHECK_EQ(file_write(&fs, EXT4_ROOT_INO, data, 1, 0), -EISDIR);

    /* Ranges past logical block 2^32 are refused before any addition can wrap. */
    CHECK_EQ(file_write(&fs, ino, data, 2, UINT64_MAX), -EFBIG);
    CHECK_EQ(file_write(&fs, ino, data, 2, 0x100000000ull * 4096u - 1u), -EFBIG);
    CHECK_EQ(file_truncate(&fs, ino, UINT64_MAX), -EFBIG);
    check_content(&fs, ino);
    close_fs(&fs);

    /* debugfs reads the same bytes, and e2fsck finds the image consistent. */
    snprintf(cmd, sizeof(cmd), "debugfs -R 'cat f' %s 2>/dev/null > %s.cat", img, img);
    CHECK_EQ(system(cmd), 0);
    {
        char cat_path[80];
        FILE *f = NULL;
        static uint8_t cat_buf[SHADOW_SIZE];
        size_t n = 0;

        snprintf(cat_path, sizeof(cat_path), "%s.cat", img);
        f = fopen(cat_path, "rb");
        CHECK(f != NULL);
        if (f != NULL) {
            n = fread(cat_buf, 1, sizeof(cat_buf), f);
            fclose(f);
            CHECK_EQ(n, (size_t)shadow_size);
            CHECK(memcmp(cat_buf, shadow, (size_t)shadow_size) == 0);
        }
        unlink(cat_path);
    }
    snprintf(cmd, sizeof(cmd), "e2fsck -fn %s >/dev/null 2>&1", img);
    CHECK_EQ(system(cmd), 0);
    unlink(img);
}

int main(void)
{
    RUN_TEST(test_write_and_truncate);
    TEST_SUMMARY();
}
