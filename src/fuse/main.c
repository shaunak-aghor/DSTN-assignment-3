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
static const char *const readwrite_options[] = {"-o", "rw"};
#define MODE_OPTION_COUNT 2

/*
 * Look through one comma-separated option list. "ro" sets *readonly, "rw" clears it,
 * so the last one wins, as in libfuse. A backslash escapes the next character, so
 * "\\," does not split and "r\\o" is read as "ro".
 */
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

/*
 * True if the FUSE options ask for a read-only mount: "-r", "-o ro" or "-oro", also
 * inside a comma list. Every option is scanned and the last "ro" or "rw" wins.
 */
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

    /* Run the mount sequence before FUSE starts, so a bad image is never mounted (2.5). */
    rc = fs_mount(&fs, image_path, wants_readonly(argc, argv));
    if (rc < 0) {
        fprintf(stderr, "%s: cannot mount '%s': %s\n", argv[0], image_path, strerror(-rc));
        return 1;
    }

    /*
     * Build [prog, MOUNTPOINT, user options, fixed options, mode]; IMAGE is not passed
     * to FUSE. "-r" is not forwarded: libfuse would apply it after a grouped "-o rw".
     * One "-o ro" or "-o rw" comes last and matches how the image was opened, so the
     * kernel mount and fs.readonly always agree.
     */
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

    /* fs_unmount is called by the destroy callback when FUSE stops. */
    rc = fuse_main(fuse_argc, fuse_argv, ext4_fuse_ops(), &fs);
    free(fuse_argv);

    /* If FUSE could not start (bad option, mount point), destroy never ran. */
    if (fs.dev.fd >= 0) {
        fs_unmount(&fs);
    }
    return rc;
}
