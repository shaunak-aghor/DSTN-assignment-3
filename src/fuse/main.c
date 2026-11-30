#include "fuse_ops.h"
#include "common.h"
#include "fs.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Options always passed to FUSE:
 *   -s                      single-threaded (AGENTS.md, section 3)
 *   -o default_permissions  the kernel checks permission bits from getattr
 * "-o ro" is added when sb_load decides the image may only be read.
 */
static const char *const fixed_options[] = {"-s", "-o", "default_permissions"};
#define FIXED_OPTION_COUNT 3
static const char *const readonly_options[] = {"-o", "ro"};
#define READONLY_OPTION_COUNT 2

/* True if the comma-separated option list contains "ro". */
static bool list_has_ro(const char *options)
{
    char list[256];
    char *opt = NULL;
    char *rest = NULL;

    strncpy(list, options, sizeof(list) - 1u);
    list[sizeof(list) - 1u] = '\0';
    opt = strtok_r(list, ",", &rest);
    while (opt != NULL) {
        if (strcmp(opt, "ro") == 0) {
            return true;
        }
        opt = strtok_r(NULL, ",", &rest);
    }
    return false;
}

/*
 * True if the FUSE options ask for a read-only mount: "-r", "-o ro", or "-oro", also
 * inside a comma list such as "-o ro,allow_other". Then the image is opened read-only.
 */
static bool wants_readonly(int argc, char *argv[])
{
    int i = 0;

    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-r") == 0) {
            return true;
        }
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc && list_has_ro(argv[i + 1])) {
            return true;
        }
        if (strncmp(argv[i], "-o", 2) == 0 && argv[i][2] != '\0' && list_has_ro(argv[i] + 2)) {
            return true;
        }
    }
    return false;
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

    /* Run the mount sequence before FUSE starts, so a bad image is never mounted (2.5). */
    rc = fs_mount(&fs, image_path, wants_readonly(argc, argv));
    if (rc < 0) {
        fprintf(stderr, "%s: cannot mount '%s': %s\n", argv[0], image_path, strerror(-rc));
        return 1;
    }

    /*
     * Build [prog, MOUNTPOINT, user options, fixed options]; IMAGE is not passed to FUSE.
     * The fixed options come last, so a user "-o rw" cannot undo a forced "-o ro".
     */
    fuse_argc = argc - 1 + FIXED_OPTION_COUNT + READONLY_OPTION_COUNT;
    fuse_argv = calloc((size_t)fuse_argc + 1u, sizeof(char *));
    if (fuse_argv == NULL) {
        fs_unmount(&fs);
        return 1;
    }

    fuse_argv[out] = argv[0];
    out++;
    for (i = 2; i < argc; i++) {
        fuse_argv[out] = argv[i];
        out++;
    }
    for (i = 0; i < FIXED_OPTION_COUNT; i++) {
        /* fuse_main does not modify its arguments; the cast only removes const. */
        fuse_argv[out] = (char *)fixed_options[i];
        out++;
    }
    if (fs.readonly) {
        for (i = 0; i < READONLY_OPTION_COUNT; i++) {
            fuse_argv[out] = (char *)readonly_options[i];
            out++;
        }
    }
    fuse_argc = out;

    /* fs_unmount is called by the destroy callback when FUSE stops. */
    rc = fuse_main(fuse_argc, fuse_argv, ext4_fuse_ops(), &fs);
    free(fuse_argv);
    return rc;
}
