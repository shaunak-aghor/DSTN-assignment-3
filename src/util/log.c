#include "log.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int log_level = 0;

void log_init(void)
{
    const char *env = getenv("EXT4FUSE_LOG");
    char *end = NULL;
    long val = 0;

    if (env == NULL || env[0] == '\0') {
        log_level = 0;
        return;
    }

    val = strtol(env, &end, 10);
    if (end == env || val <= 0) {
        log_level = 0;
    } else if (val >= 2) {
        log_level = 2;
    } else {
        log_level = 1;
    }
}

void log_write(int level, const char *tag, const char *module, int line, const char *fmt, ...)
{
    /*
     * fprintf may change errno, even when it succeeds. Callers often log an
     * error and then return -errno, so errno must be the same on return.
     */
    int saved_errno = errno;
    const char *slash = NULL;
    const char *mod_name = module;
    va_list ap;

    if (level > log_level) {
        errno = saved_errno;
        return;
    }

    slash = strrchr(module, '/');
    if (slash != NULL && slash[1] != '\0') {
        mod_name = slash + 1;
    }

    fprintf(stderr, "[%s] %s:%d: ", tag, mod_name, line);

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);

    fputc('\n', stderr);

    errno = saved_errno;
}
