#include "byteorder.h"
#include "check.h"
#include "ext4_disk.h"

#include <stdio.h>

static void test_superblock_from_small_image(void)
{
    FILE *image = fopen("tests/images/small.img", "rb");
    struct ext4_super_block sb = {0};
    int seek_result = 0;
    size_t read_count = 0;

    CHECK(image != NULL);
    if (image == NULL) {
        return;
    }

    seek_result = fseek(image, 1024L, SEEK_SET);
    CHECK_EQ(seek_result, 0);
    if (seek_result != 0) {
        (void)fclose(image);
        return;
    }

    read_count = fread(&sb, sizeof(sb), 1, image);
    CHECK_EQ(read_count, (size_t)1);
    if (read_count == 1) {
        CHECK_EQ(le16(sb.s_magic), (uint16_t)EXT4_SUPER_MAGIC);
    }

    CHECK_EQ(fclose(image), 0);
}

int main(void)
{
    RUN_TEST(test_superblock_from_small_image);
    TEST_SUMMARY();
}
