#include "blockdev.h"
#include "check.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_block_write_read_and_eof(void)
{
    char path[] = "/tmp/ext4fuse-blockdev-XXXXXX";
    uint8_t expected[BDEV_BLOCK_SIZE];
    uint8_t actual[BDEV_BLOCK_SIZE];
    uint8_t bytes[32];
    struct blockdev dev = {.fd = -1, .writable = false};
    int temp_fd = -1;
    int result = 0;
    size_t i = 0;

    temp_fd = mkstemp(path);
    CHECK(temp_fd >= 0);
    if (temp_fd < 0) {
        return;
    }
    CHECK_EQ(close(temp_fd), 0);

    result = bdev_open(&dev, path, true);
    CHECK_EQ(result, 0);
    if (result != 0) {
        CHECK_EQ(unlink(path), 0);
        return;
    }

    for (i = 0; i < sizeof(expected); i++) {
        expected[i] = (uint8_t)(i & 0xFFu);
    }
    memset(actual, 0, sizeof(actual));

    CHECK_EQ(bdev_write(&dev, 1, expected), 0);
    CHECK_EQ(bdev_flush(&dev), 0);
    CHECK_EQ(bdev_read(&dev, 1, actual), 0);
    CHECK(memcmp(expected, actual, sizeof(expected)) == 0);

    memset(bytes, 0, sizeof(bytes));
    CHECK_EQ(bdev_read_bytes(&dev, BDEV_BLOCK_SIZE, sizeof(bytes), bytes), 0);
    CHECK(memcmp(expected, bytes, sizeof(bytes)) == 0);

    CHECK_EQ(bdev_read(&dev, 2, actual), -EIO);
    CHECK_EQ(bdev_read_bytes(&dev, 2u * BDEV_BLOCK_SIZE, sizeof(bytes), bytes), -EIO);

    CHECK_EQ(bdev_close(&dev), 0);
    CHECK_EQ(unlink(path), 0);
}

static void test_read_only_device(void)
{
    char path[] = "/tmp/ext4fuse-blockdev-ro-XXXXXX";
    uint8_t block[BDEV_BLOCK_SIZE] = {0};
    struct blockdev dev = {.fd = -1, .writable = false};
    int temp_fd = -1;
    int result = 0;

    temp_fd = mkstemp(path);
    CHECK(temp_fd >= 0);
    if (temp_fd < 0) {
        return;
    }
    CHECK_EQ(close(temp_fd), 0);

    result = bdev_open(&dev, path, false);
    CHECK_EQ(result, 0);
    if (result == 0) {
        CHECK_EQ(bdev_write(&dev, 0, block), -EROFS);
        CHECK_EQ(bdev_close(&dev), 0);
    }
    CHECK_EQ(unlink(path), 0);
}

int main(void)
{
    RUN_TEST(test_block_write_read_and_eof);
    RUN_TEST(test_read_only_device);
    TEST_SUMMARY();
}
