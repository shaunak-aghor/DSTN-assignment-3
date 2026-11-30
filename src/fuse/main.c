#include "fuse_ops.h"
#include "common.h"
#include "fs.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// options always passed to FUSE
static const char *const fixed_options[] = {"-s", "-o", "default_permissions"};
#define FIXED_OPTION_COUNT 3
static const char *const readonly_options[] = {"-o", "ro"};
static const char *const readwrite_options[] = {"-o", "rw"};
#define MODE_OPTION_COUNT 2

// Look through one comma-seperated option list
static void scan_option_list(const char *options, bool *readonly)
{
    char opt[256];
    size_t len = 0;
    size_t i = 0;
    bool done = false;

    while (!done) {
        char c = options[i];

        if (c == '\\' && options[i + 1] != '\0') {
            if (len + 1u < sizeof(opt)) {
                opt[len] = options[i + 1];
                len++;
            }
            i += 2u;
            continue;
        }
        if (c == ',' || c == '\0') {
            opt[len] = '\0';
            if (strcmp(opt, "ro") == 0) {
                *readonly = true;
            }
            if (strcmp(opt, "rw") == 0) {
                *readonly = false;
            }
            len = 0;
            if (c == '\0') {
                done = true;
            }
        } else if (len + 1u < sizeof(opt)) {
            opt[len] = c;
            len++;
        }
        i++;
    }
}

// True if the FUSE options ask for a read-only mount
static bool wants_readonly(int argc, char *argv[])
{
    bool readonly = false;
    int i = 0;

    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-r") == 0) {
            readonly = true;
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            scan_option_list(argv[i + 1], &readonly);
            i++;
        } else if (strncmp(argv[i], "-o", 2) == 0 && argv[i][2] != '\0') {
            scan_option_list(argv[i] + 2, &readonly);
        }
    }
    return readonly;
}

static void print_usage(const char *prog)
{
    fprintf(stderr, "usage: %s IMAGE MOUNTPOINT [FUSE options]\n", prog);
}

int main(int argc, char *argv[])
{
    const char *image_path = NULL;
    struct fs fs;
    char **fuse_argv = NULL;
    int fuse_argc = 0;
    int out = 0;
    int i = 0;
    int rc = 0;

    log_init();

    if (argc < 3 || argv[1][0] == '-' || argv[2][0] == '-') {
        print_usage(argv[0]);
        return 2;
    }
    image_path = argv[1];

    /* Run the mount sequence befroe FUSE starts, so a bad image is never mounted. */
    rc = fs_mount(&fs, image_path, wants_readonly(argc, argv));
    if (rc < 0) {
        fprintf(stderr, "%s: cannot mount '%s': %s\n", argv[0], image_path, strerror(-rc));
        return 1;
    }

    // build [prog, MOUNTPOINT, user options, fixed options, mode]; IMAGE is not passed to FUSE
    fuse_argc = argc - 1 + FIXED_OPTION_COUNT + MODE_OPTION_COUNT;
    fuse_argv = calloc((size_t)fuse_argc + 1u, sizeof(char *));
    if (fuse_argv == NULL) {
        fs_unmount(&fs);
        return 1;
    }

    fuse_argv[out] = argv[0];
    out++;
    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-r") == 0) {
            continue;
        }
        fuse_argv[out] = argv[i];
        out++;
    }
    for (i = 0; i < FIXED_OPTION_COUNT; i++) {
        /* fuse_main does not modify its arguments; the cast only removes const. */
        fuse_argv[out] = (char *)fixed_options[i];
        out++;
    }
    for (i = 0; i < MODE_OPTION_COUNT; i++) {
        if (fs.readonly) {
            fuse_argv[out] = (char *)readonly_options[i];
        } else {
            fuse_argv[out] = (char *)readwrite_options[i];
        }
        out++;
    }
    fuse_argc = out;

    // fs_unmount is called by the destroy callback when FUSE stops.
    rc = fuse_main(fuse_argc, fuse_argv, ext4_fuse_ops(), &fs);
    free(fuse_argv);

    /* If FUSE could not start (bad option, mount point), destroy never ran. */
    if (fs.dev.fd >= 0) {
        fs_unmount(&fs);
    }
    return rc;
}
