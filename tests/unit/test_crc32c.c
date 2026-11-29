#include "crc32c.h"
#include "check.h"

static void test_crc32c_standard(void)
{
    uint32_t raw = crc32c(~0u, "123456789", 9);

    CHECK_EQ(~raw, (uint32_t)0xE3069283u);
}

static void test_crc32c_empty(void)
{
    CHECK_EQ(crc32c(0u, "", 0), (uint32_t)0u);
    CHECK_EQ(crc32c(0x12345678u, "", 0), (uint32_t)0x12345678u);
}

static void test_crc32c_chaining(void)
{
    uint32_t full = crc32c(~0u, "123456789", 9);
    uint32_t part1 = crc32c(~0u, "1234", 4);
    uint32_t part2 = crc32c(part1, "56789", 5);

    CHECK_EQ(part2, full);
}

static void test_crc32c_zeros(void)
{
    uint8_t zeros[32] = {0};
    uint32_t raw = crc32c(~0u, zeros, sizeof(zeros));

    /* Standard CRC32C of 32 zero bytes is 0x8A9136AA. */
    CHECK_EQ(~raw, (uint32_t)0x8A9136AAu);
}

int main(void)
{
    RUN_TEST(test_crc32c_standard);
    RUN_TEST(test_crc32c_empty);
    RUN_TEST(test_crc32c_chaining);
    RUN_TEST(test_crc32c_zeros);
    TEST_SUMMARY();
}
