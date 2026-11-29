#ifndef EXT4FUSE_CHECK_H
#define EXT4FUSE_CHECK_H

#include <stdint.h>
#include <stdio.h>

static int check_tests_run = 0;
static int check_tests_failed = 0;
static int check_current_failed = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            check_current_failed = 1; \
        } \
    } while (0)

#define CHECK_EQ_U32(actual, expected) \
    do { \
        uint32_t check_actual_u32 = (uint32_t)(actual); \
        uint32_t check_expected_u32 = (uint32_t)(expected); \
        if (check_actual_u32 != check_expected_u32) { \
            fprintf(stderr, "FAIL %s:%d: %s != %s (%u != %u)\n", \
                    __FILE__, __LINE__, #actual, #expected, \
                    (unsigned)check_actual_u32, (unsigned)check_expected_u32); \
            check_current_failed = 1; \
        } \
    } while (0)

#define CHECK_EQ(actual, expected) \
    do { \
        if ((actual) != (expected)) { \
            fprintf(stderr, "FAIL %s:%d: %s != %s\n", \
                    __FILE__, __LINE__, #actual, #expected); \
            check_current_failed = 1; \
        } \
    } while (0)

#define RUN(fn) \
    do { \
        check_current_failed = 0; \
        check_tests_run++; \
        fn(); \
        if (check_current_failed != 0) { \
            check_tests_failed++; \
            fprintf(stderr, "FAIL %s\n", #fn); \
        } else { \
            printf("PASS %s\n", #fn); \
        } \
    } while (0)

#define RUN_TEST(fn) RUN(fn)

#define TEST_SUMMARY() \
    do { \
        if (check_tests_failed != 0) { \
            fprintf(stderr, "%d/%d tests failed\n", check_tests_failed, check_tests_run); \
            return 1; \
        } \
        printf("%d tests passed\n", check_tests_run); \
        return 0; \
    } while (0)

#endif
