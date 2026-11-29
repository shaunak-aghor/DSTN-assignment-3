#include "fuse_ops.h"
#include "common.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void print_usage(const char *prog)
{
    fprintf(stderr, "usage: %s IMAGE MOUNTPOINT [FUSE options]\n", prog);
}

int main(int argc, char *argv[])
{
    const char *image_path = NULL;
    struct stat st;
    char **fuse_argv = NULL;
    int fuse_argc = 0;
    int i = 0;
    int rc = 0;

    log_init();

    if (argc < 3 || argv[1][0] == '-' || argv[2][0] == '-') {
        print_usage(argv[0]);
        return 2;
    }

    image_path = argv[1];
    if (stat(image_path, &st) != 0) {
        LOG_ERR("cannot access image '%s': %s", image_path, strerror(errno));
        fprintf(stderr, "%s: cannot access '%s': %s\n", argv[0], image_path, strerror(errno));
        return 1;
    }

    /* Build [prog, "-s", MOUNTPOINT, ...options] to enforce single-threaded mode. */
    fuse_argc = argc;
    fuse_argv = calloc((size_t)fuse_argc + 1u, sizeof(char *));
    if (fuse_argv == NULL) {
        return 1;
    }

    fuse_argv[0] = argv[0];
    fuse_argv[1] = "-s";
    for (i = 2; i < argc; i++) {
        fuse_argv[i] = argv[i];
    }

    rc = fuse_main(fuse_argc, fuse_argv, ext4_fuse_ops(), NULL);
    free(fuse_argv);
    return rc;
}
