#include "check.h"

static void test_check_true_condition(void)
{
    CHECK(1 == 1);
}

static void test_check_eq_u32(void)
{
    uint32_t actual = 0xEF53u;
    uint32_t expected = 0xEF53u;

    CHECK_EQ_U32(actual, expected);
}

int main(void)
{
    RUN(test_check_true_condition);
    RUN(test_check_eq_u32);
    TEST_SUMMARY();
}
