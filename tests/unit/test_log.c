#include "log.h"
#include "check.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void capture_logs(const char *env_val, char *out, size_t out_size)
{
    int pipefd[2];
    int saved_stderr = -1;
    ssize_t nread = 0;
    size_t total = 0;

    if (env_val == NULL) {
        unsetenv("EXT4FUSE_LOG");
    } else {
        setenv("EXT4FUSE_LOG", env_val, 1);
    }

    log_init();

    CHECK_EQ(pipe(pipefd), 0);
    fflush(stderr);
    saved_stderr = dup(STDERR_FILENO);
    CHECK(saved_stderr >= 0);
    CHECK(dup2(pipefd[1], STDERR_FILENO) >= 0);
    close(pipefd[1]);

    LOG_ERR("err_msg %d", 1);
    LOG_WARN("warn_msg %d", 2);
    LOG_INFO("info_msg");
    LOG_DEBUG("debug_msg %s", "hi");
    fflush(stderr);

    CHECK(dup2(saved_stderr, STDERR_FILENO) >= 0);
    close(saved_stderr);

    while (total + 1 < out_size) {
        nread = read(pipefd[0], out + total, out_size - 1 - total);
        if (nread <= 0) {
            break;
        }
        total += (size_t)nread;
    }
    out[total] = '\0';
    close(pipefd[0]);
}

static void test_log_disabled_by_default(void)
{
    char buf[1024];

    capture_logs(NULL, buf, sizeof(buf));
    CHECK_EQ(buf[0], '\0');

    capture_logs("0", buf, sizeof(buf));
    CHECK_EQ(buf[0], '\0');
}

static void test_log_level_info(void)
{
    char buf[1024];

    capture_logs("1", buf, sizeof(buf));
    CHECK(strstr(buf, "[ERR] test_log.c:") != NULL);
    CHECK(strstr(buf, "err_msg 1") != NULL);
    CHECK(strstr(buf, "[WARN] test_log.c:") != NULL);
    CHECK(strstr(buf, "warn_msg 2") != NULL);
    CHECK(strstr(buf, "[INFO] test_log.c:") != NULL);
    CHECK(strstr(buf, "info_msg") != NULL);
    CHECK(strstr(buf, "debug_msg") == NULL);
}

static void test_log_level_debug(void)
{
    char buf[1024];

    capture_logs("2", buf, sizeof(buf));
    CHECK(strstr(buf, "[ERR] test_log.c:") != NULL);
    CHECK(strstr(buf, "[WARN] test_log.c:") != NULL);
    CHECK(strstr(buf, "[INFO] test_log.c:") != NULL);
    CHECK(strstr(buf, "[DEBUG] test_log.c:") != NULL);
    CHECK(strstr(buf, "debug_msg hi") != NULL);
}

int main(void)
{
    RUN_TEST(test_log_disabled_by_default);
    RUN_TEST(test_log_level_info);
    RUN_TEST(test_log_level_debug);
    TEST_SUMMARY();
}
