#include "check.h"
#include "ext4_disk.h"
#include "fs.h"
#include "namei.h"
#include "super.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char img_path[64];

/* Run a shell command and read one unsigned number from its output. */
static int read_number_from_command(const char *cmd, uint32_t *out)
{
    FILE *pipe = popen(cmd, "r");
    unsigned int value = 0;
    int matched = 0;

    if (pipe == NULL) {
        return -1;
    }
    matched = fscanf(pipe, "%u", &value);
    pclose(pipe);
    if (matched != 1) {
        return -1;
    }
    *out = value;
    return 0;
}

/* Inode number of path as reported by debugfs (the reference). */
static uint32_t debugfs_ino(const char *path)
{
    char cmd[256];
    uint32_t ino = 0;

    snprintf(cmd, sizeof(cmd),
             "debugfs -R 'stat %s' %s 2>/dev/null | sed -n 's/^Inode: \\([0-9]*\\).*/\\1/p'",
             path, img_path);
    CHECK_EQ(read_number_from_command(cmd, &ino), 0);
    return ino;
}

/*
 * Build the test image with debugfs:
 *   /docs/notes/a.txt, fast -> docs/notes/a.txt, slow -> long relative target,
 *   abs -> /docs, lnk -> docs, loop1 <-> loop2.
 */
static int build_image(const char *long_target)
{
    char cmd[1024];
    FILE *data = NULL;
    int fd = -1;

    strcpy(img_path, "/tmp/test_namei_XXXXXX");
    fd = mkstemp(img_path);
    if (fd < 0) {
        return -1;
    }
    close(fd);

    data = fopen("/tmp/test_namei_a.txt", "w");
    if (data == NULL) {
        return -1;
    }
    fputs("hello\n", data);
    fclose(data);

    snprintf(cmd, sizeof(cmd),
             "cp tests/images/small.img %s && debugfs -w -f - %s >/dev/null 2>&1 <<'EOF'\n"
             "mkdir docs\n"
             "mkdir docs/notes\n"
             "write /tmp/test_namei_a.txt docs/notes/a.txt\n"
             "symlink fast docs/notes/a.txt\n"
             "symlink slow %s\n"
             "symlink abs /docs\n"
             "symlink lnk docs\n"
             "symlink loop1 loop2\n"
             "symlink loop2 loop1\n"
             "EOF",
             img_path, img_path, long_target);
    if (system(cmd) != 0) {
        return -1;
    }
    unlink("/tmp/test_namei_a.txt");
    return 0;
}

static void test_namei_against_debugfs(void)
{
    char long_target[128];
    char name[NAMEI_NAME_MAX + 1u];
    char too_long[300];
    char buf[256];
    struct fs fs;
    uint32_t ino = 0;
    uint32_t a_txt = 0;
    uint32_t docs = 0;
    uint32_t notes = 0;
    int rc = 0;

    /* A target of 91 bytes does not fit in i_block, so debugfs makes a slow link. */
    strcpy(long_target, "docs/notes/");
    memset(long_target + 11, 'x', 80);
    long_target[91] = '\0';

    CHECK_EQ(build_image(long_target), 0);

    memset(&fs, 0, sizeof(fs));
    CHECK_EQ(bdev_open(&fs.dev, img_path, false), 0);
    CHECK_EQ(sb_load(&fs), 0);
    CHECK_EQ(gdt_load(&fs), 0);

    a_txt = debugfs_ino("/docs/notes/a.txt");
    docs = debugfs_ino("/docs");
    notes = debugfs_ino("/docs/notes");

    /* Plain paths, "." and "..", repeated and trailing '/'. */
    CHECK_EQ(namei(&fs, "/", EXT4_ROOT_INO, true, &ino), 0);
    CHECK_EQ_U32(ino, EXT4_ROOT_INO);
    CHECK_EQ(namei(&fs, "/docs/notes/a.txt", EXT4_ROOT_INO, true, &ino), 0);
    CHECK_EQ_U32(ino, a_txt);
    CHECK_EQ(namei(&fs, "//docs/./notes/../notes//a.txt", EXT4_ROOT_INO, true, &ino), 0);
    CHECK_EQ_U32(ino, a_txt);
    CHECK_EQ(namei(&fs, "/docs/notes/", EXT4_ROOT_INO, true, &ino), 0);
    CHECK_EQ_U32(ino, notes);

    /* A relative path starts at the given directory. */
    CHECK_EQ(namei(&fs, "notes/a.txt", docs, true, &ino), 0);
    CHECK_EQ_U32(ino, a_txt);

    /* The last component is followed only when follow_last is true. */
    CHECK_EQ(namei(&fs, "/fast", EXT4_ROOT_INO, false, &ino), 0);
    CHECK_EQ_U32(ino, debugfs_ino("/fast"));
    CHECK_EQ(namei(&fs, "/fast", EXT4_ROOT_INO, true, &ino), 0);
    CHECK_EQ_U32(ino, a_txt);

    /* A link in the middle is always followed; absolute targets restart at the root. */
    CHECK_EQ(namei(&fs, "/lnk/notes/a.txt", EXT4_ROOT_INO, false, &ino), 0);
    CHECK_EQ_U32(ino, a_txt);
    CHECK_EQ(namei(&fs, "/abs/notes", EXT4_ROOT_INO, false, &ino), 0);
    CHECK_EQ_U32(ino, notes);

    /* A trailing '/' requires a directory and follows a link in the last component. */
    CHECK_EQ(namei(&fs, "/docs/notes/a.txt/", EXT4_ROOT_INO, true, &ino), -ENOTDIR);
    CHECK_EQ(namei(&fs, "/lnk/", EXT4_ROOT_INO, false, &ino), 0);
    CHECK_EQ_U32(ino, docs);
    CHECK_EQ(namei(&fs, "/fast/", EXT4_ROOT_INO, false, &ino), -ENOTDIR);

    /* "." needs a directory too; "/docs/." is the directory itself. */
    CHECK_EQ(namei(&fs, "/docs/notes/a.txt/.", EXT4_ROOT_INO, true, &ino), -ENOTDIR);
    CHECK_EQ(namei(&fs, "/docs/.", EXT4_ROOT_INO, true, &ino), 0);
    CHECK_EQ_U32(ino, docs);
    CHECK_EQ(namei(&fs, ".", docs, true, &ino), 0);
    CHECK_EQ_U32(ino, docs);

    /* An empty path names nothing. */
    CHECK_EQ(namei(&fs, "", docs, true, &ino), -ENOENT);

    /* Errors. */
    CHECK_EQ(namei(&fs, "/missing", EXT4_ROOT_INO, true, &ino), -ENOENT);
    CHECK_EQ(namei(&fs, "/docs/notes/a.txt/x", EXT4_ROOT_INO, true, &ino), -ENOTDIR);
    CHECK_EQ(namei(&fs, "/loop1", EXT4_ROOT_INO, true, &ino), -ELOOP);
    CHECK_EQ(namei(&fs, "/loop1", EXT4_ROOT_INO, false, &ino), 0);
    memset(too_long, 'n', 299);
    too_long[0] = '/';
    too_long[299] = '\0';
    CHECK_EQ(namei(&fs, too_long, EXT4_ROOT_INO, true, &ino), -ENAMETOOLONG);

    /* readlink: fast and slow links, and a buffer that is too small. */
    rc = do_readlink(&fs, debugfs_ino("/fast"), buf, sizeof(buf));
    CHECK_EQ(rc, 16);
    CHECK(strcmp(buf, "docs/notes/a.txt") == 0);
    rc = do_readlink(&fs, debugfs_ino("/slow"), buf, sizeof(buf));
    CHECK_EQ(rc, 91);
    CHECK(strcmp(buf, long_target) == 0);
    rc = do_readlink(&fs, debugfs_ino("/fast"), buf, 5u);
    CHECK_EQ(rc, 16);
    CHECK(strcmp(buf, "docs") == 0);
    CHECK_EQ(do_readlink(&fs, a_txt, buf, sizeof(buf)), -EINVAL);

    /* namei_parent splits off the last component. */
    CHECK_EQ(namei_parent(&fs, "/docs/notes/new.txt", &ino, name), 0);
    CHECK_EQ_U32(ino, notes);
    CHECK(strcmp(name, "new.txt") == 0);
    CHECK_EQ(namei_parent(&fs, "/top", &ino, name), 0);
    CHECK_EQ_U32(ino, EXT4_ROOT_INO);
    CHECK(strcmp(name, "top") == 0);
    CHECK_EQ(namei_parent(&fs, "/docs/sub/", &ino, name), 0);
    CHECK_EQ_U32(ino, docs);
    CHECK(strcmp(name, "sub") == 0);
    CHECK_EQ(namei_parent(&fs, "/", &ino, name), -EINVAL);
    CHECK_EQ(namei_parent(&fs, "/missing/x", &ino, name), -ENOENT);
    CHECK_EQ(namei_parent(&fs, "/docs/notes/a.txt/new", &ino, name), -ENOTDIR);

    gdt_free(&fs);
    bdev_close(&fs.dev);
    unlink(img_path);
}

static void test_trailing_slash(void)
{
    CHECK(namei_has_trailing_slash("docs/"));
    CHECK(namei_has_trailing_slash("/a/lnk//"));
    CHECK(!namei_has_trailing_slash("/a/b"));
    CHECK(!namei_has_trailing_slash("/"));
    CHECK(!namei_has_trailing_slash("//"));
    CHECK(!namei_has_trailing_slash(""));
}

int main(void)
{
    RUN_TEST(test_trailing_slash);
    RUN_TEST(test_namei_against_debugfs);
    TEST_SUMMARY();
}
