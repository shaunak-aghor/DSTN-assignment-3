#include "backup.h"
#include "fs.h"
#include "log.h"

#include <stdio.h>
#include <string.h>

static void print_usage(const char *prog)
{
    fprintf(stderr, "usage:\n");
    fprintf(stderr, "  %s save IMAGE OUT\n", prog);
    fprintf(stderr, "  %s restore BACKUP IMAGE\n", prog);
}

static int cmd_save(const char *image_path, const char *out_path)
{
    struct fs fs;
    int rc = 0;

    rc = fs_mount(&fs, image_path, true);
    if (rc < 0) {
        fprintf(stderr, "ext4backup: cannot mount '%s': %s\n", image_path, strerror(-rc));
        return 1;
    }

    rc = backup_save(&fs, out_path);
    fs_unmount(&fs);
    if (rc < 0) {
        fprintf(stderr, "ext4backup: save failed: %s\n", strerror(-rc));
        return 1;
    }

    return 0;
}

static int cmd_restore(const char *backup_path, const char *image_path)
{
    int rc = backup_restore(backup_path, image_path);

    if (rc < 0) {
        fprintf(stderr, "ext4backup: restore failed: %s\n", strerror(-rc));
        return 1;
    }

    return 0;
}

int main(int argc, char *argv[])
{
    log_init();

    if (argc != 4) {
        print_usage(argv[0]);
        return 2;
    }

    if (strcmp(argv[1], "save") == 0) {
        return cmd_save(argv[2], argv[3]);
    }

    if (strcmp(argv[1], "restore") == 0) {
        return cmd_restore(argv[2], argv[3]);
    }

    print_usage(argv[0]);
    return 2;
}
