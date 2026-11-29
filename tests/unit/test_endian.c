#include "common.h"
#include "byteorder.h"
#include "check.h"

static void test_le_bytes(void)
{
    uint8_t magic[2] = {0x53, 0xEF};
    uint8_t buf4[4] = {0x78, 0x56, 0x34, 0x12};
    uint8_t buf8[8] = {0xEF, 0xCD, 0xAB, 0x90, 0x78, 0x56, 0x34, 0x12};

    CHECK_EQ(le16_at(magic), (uint16_t)0xEF53u);
    CHECK_EQ(le32_at(buf4), (uint32_t)0x12345678u);
    CHECK_EQ(le64_at(buf8), (uint64_t)0x1234567890ABCDEFULL);
}

static void test_le_roundtrip(void)
{
    uint16_t v16 = 0;
    uint32_t v32 = 0;
    uint64_t v64 = 0;
    uint8_t unaligned[16] = {0};

    set_le16(&v16, 0xEF53u);
    CHECK_EQ(le16(v16), (uint16_t)0xEF53u);

    set_le32(&v32, 0xDEADBEEFu);
    CHECK_EQ(le32(v32), (uint32_t)0xDEADBEEFu);

    set_le64(&v64, 0x0123456789ABCDEFULL);
    CHECK_EQ(le64(v64), (uint64_t)0x0123456789ABCDEFULL);

    set_le16(unaligned + 1, 0xBEEFu);
    CHECK_EQ(unaligned[1], 0xEFu);
    CHECK_EQ(unaligned[2], 0xBEu);
    CHECK_EQ(le16_at(unaligned + 1), (uint16_t)0xBEEFu);

    set_le32(unaligned + 3, 0x12345678u);
    CHECK_EQ(le32_at(unaligned + 3), (uint32_t)0x12345678u);

    set_le64(unaligned + 5, 0xFEDCBA9876543210ULL);
    CHECK_EQ(le64_at(unaligned + 5), (uint64_t)0xFEDCBA9876543210ULL);
}

static void test_be_roundtrip(void)
{
    uint8_t jbd_magic[4] = {0xC0, 0x3B, 0x39, 0x98};
    uint16_t v16 = 0;
    uint32_t v32 = 0;
    uint64_t v64 = 0;
    uint8_t unaligned[16] = {0};

    CHECK_EQ(be32_at(jbd_magic), (uint32_t)0xC03B3998u);

    set_be16(&v16, 0x1234u);
    CHECK_EQ(be16(v16), (uint16_t)0x1234u);

    set_be32(&v32, 0xC03B3998u);
    CHECK_EQ(be32(v32), (uint32_t)0xC03B3998u);

    set_be64(&v64, 0x0123456789ABCDEFULL);
    CHECK_EQ(be64(v64), (uint64_t)0x0123456789ABCDEFULL);

    set_be16(unaligned + 1, 0xABCDu);
    CHECK_EQ(unaligned[1], 0xABu);
    CHECK_EQ(unaligned[2], 0xCDu);
    CHECK_EQ(be16_at(unaligned + 1), (uint16_t)0xABCDu);

    set_be32(unaligned + 3, 0xC03B3998u);
    CHECK_EQ(unaligned[3], 0xC0u);
    CHECK_EQ(unaligned[4], 0x3Bu);
    CHECK_EQ(unaligned[5], 0x39u);
    CHECK_EQ(unaligned[6], 0x98u);
    CHECK_EQ(be32_at(unaligned + 3), (uint32_t)0xC03B3998u);

    set_be64(unaligned + 7, 0x1122334455667788ULL);
    CHECK_EQ(be64_at(unaligned + 7), (uint64_t)0x1122334455667788ULL);
}

static void test_common_macros(void)
{
    struct fs *unused = NULL;
    (void)unused;

    CHECK_EQ(MIN(3, 7), 3);
    CHECK_EQ(MIN(9, 2), 2);
    CHECK_EQ(MAX(3, 7), 7);
    CHECK_EQ(MAX(9, 2), 9);
    CHECK_EQ(DIV_ROUND_UP(0, 4096), 0);
    CHECK_EQ(DIV_ROUND_UP(1, 4096), 1);
    CHECK_EQ(DIV_ROUND_UP(4096, 4096), 1);
    CHECK_EQ(DIV_ROUND_UP(4097, 4096), 2);
}

int main(void)
{
    RUN_TEST(test_le_bytes);
    RUN_TEST(test_le_roundtrip);
    RUN_TEST(test_be_roundtrip);
    RUN_TEST(test_common_macros);
    TEST_SUMMARY();
}
