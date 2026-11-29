#include "fuse_ops.h"
#include "common.h"
#include "log.h"

#include <stdio.h>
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

    log_init();

    if (argc < 3 || argv[1][0] == '-') {
        print_usage(argv[0]);
        return 2;
    }

    image_path = argv[1];
    if (stat(image_path, &st) != 0) {
        LOG_ERR("cannot access image '%s': %s", image_path, strerror(errno));
        fprintf(stderr, "%s: cannot access '%s': %s\n", argv[0], image_path, strerror(errno));
        return 1;
    }

    /* Drop IMAGE from argv so fuse_main sees: prog MOUNTPOINT [FUSE options]. */
    argv[1] = argv[0];
    return fuse_main(argc - 1, argv + 1, ext4_fuse_ops(), NULL);
}
