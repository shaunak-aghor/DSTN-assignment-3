#include "byteorder.h"
#include "check.h"
#include "csum.h"
#include "ext4_disk.h"
#include "fs.h"
#include "fsops.h"
#include "super.h"

#include <fcntl.h>
#include <sys/sysmacros.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char img_path[64];

/* Run a shell command and read one unsigned number from its output. */
static int read_number_from_command(const char *cmd, unsigned long *out)
{
    FILE *pipe = popen(cmd, "r");
    unsigned long value = 0;
    int matched = 0;

    if (pipe == NULL) {
        return -1;
    }
    matched = fscanf(pipe, "%lu", &value);
    pclose(pipe);
    if (matched != 1) {
        return -1;
    }
    *out = value;
    return 0;
}

/* One numeric field of "debugfs stat", for example field "Links" of "/docs". */
static unsigned long debugfs_field(const char *path, const char *field)
{
    char cmd[320];
    unsigned long value = 0;

    snprintf(cmd, sizeof(cmd),
             "debugfs -R 'stat %s' %s 2>/dev/null | tr ' ' '\\n' | "
             "grep -A1 -x '%s:' | tail -1",
             path, img_path, field);
    CHECK_EQ(read_number_from_command(cmd, &value), 0);
    return value;
}

static int build_image(void)
{
    char cmd[512];
    FILE *data = NULL;
    int fd = -1;

    strcpy(img_path, "/tmp/test_fsops_XXXXXX");
    fd = mkstemp(img_path);
    if (fd < 0) {
        return -1;
    }
    close(fd);

    data = fopen("/tmp/test_fsops_a.txt", "w");
    if (data == NULL) {
        return -1;
    }
    fputs("hello fsops\n", data);
    fclose(data);

    snprintf(cmd, sizeof(cmd),
             "cp tests/images/small.img %s && debugfs -w -f - %s >/dev/null 2>&1 <<'EOF'\n"
             "mkdir docs\n"
             "write /tmp/test_fsops_a.txt docs/a.txt\n"
             "symlink fast docs/a.txt\n"
             "EOF",
             img_path, img_path);
    if (system(cmd) != 0) {
        return -1;
    }
    unlink("/tmp/test_fsops_a.txt");
    return 0;
}

struct names {
    int count;
    bool has_dot;
    bool has_dotdot;
    bool has_docs;
    bool has_fast;
    uint8_t docs_type;
};

static int collect_name(void *arg, const char *name, uint32_t ino, uint8_t file_type)
{
    struct names *names = (struct names *)arg;

    (void)ino;
    names->count++;
    if (strcmp(name, ".") == 0) {
        names->has_dot = true;
    }
    if (strcmp(name, "..") == 0) {
        names->has_dotdot = true;
    }
    if (strcmp(name, "docs") == 0) {
        names->has_docs = true;
        names->docs_type = file_type;
    }
    if (strcmp(name, "fast") == 0) {
        names->has_fast = true;
    }
    return 0;
}

static void test_fsops_read_side(void)
{
    struct fs fs;
    struct stat st;
    struct statvfs sv;
    struct names names;
    char buf[64];
    uint32_t ino = 0;
    ssize_t got = 0;

    CHECK_EQ(build_image(), 0);
    CHECK_EQ(fs_mount(&fs, img_path, true), 0);

    /* getattr matches debugfs. */
    CHECK_EQ(fs_getattr(&fs, "/docs/a.txt", &st), 0);
    CHECK(st.st_ino == (ino_t)debugfs_field("/docs/a.txt", "Inode"));
    CHECK(S_ISREG(st.st_mode));
    CHECK_EQ(st.st_size, (off_t)12);
    CHECK(st.st_nlink == (nlink_t)debugfs_field("/docs/a.txt", "Links"));
    CHECK_EQ(fs_getattr(&fs, "/docs", &st), 0);
    CHECK(S_ISDIR(st.st_mode));
    CHECK(st.st_nlink == (nlink_t)debugfs_field("/docs", "Links"));

    /* getattr does not follow a link in the last component (lstat). */
    CHECK_EQ(fs_getattr(&fs, "/fast", &st), 0);
    CHECK(S_ISLNK(st.st_mode));
    CHECK_EQ(fs_getattr(&fs, "/missing", &st), -ENOENT);

    /* readdir lists ".", "..", and the entries created by debugfs. */
    memset(&names, 0, sizeof(names));
    CHECK_EQ(fs_readdir(&fs, "/", collect_name, &names), 0);
    CHECK(names.has_dot);
    CHECK(names.has_dotdot);
    CHECK(names.has_docs);
    CHECK(names.has_fast);
    CHECK_EQ(names.docs_type, (uint8_t)EXT4_FT_DIR);
    CHECK_EQ(names.count, 5);

    /* open + read; a directory cannot be opened as a file. */
    CHECK_EQ(fs_open(&fs, "/docs/a.txt", &ino), 0);
    got = fs_read(&fs, ino, buf, sizeof(buf), 0);
    CHECK_EQ(got, (ssize_t)12);
    CHECK(memcmp(buf, "hello fsops\n", 12) == 0);
    got = fs_read(&fs, ino, buf, sizeof(buf), 6);
    CHECK_EQ(got, (ssize_t)6);
    CHECK(memcmp(buf, "fsops\n", 6) == 0);
    CHECK_EQ(fs_open(&fs, "/docs", &ino), -EISDIR);

    /* open follows a link in the last component. */
    CHECK_EQ(fs_open(&fs, "/fast", &ino), 0);
    CHECK(ino == (uint32_t)debugfs_field("/docs/a.txt", "Inode"));

    /* readlink returns a NUL-terminated string, cut to the buffer size. */
    CHECK_EQ(fs_readlink(&fs, "/fast", buf, sizeof(buf)), 0);
    CHECK(strcmp(buf, "docs/a.txt") == 0);
    CHECK_EQ(fs_readlink(&fs, "/fast", buf, 5u), 0);
    CHECK(strcmp(buf, "docs") == 0);

    /* statfs uses the superblock counts. */
    CHECK_EQ(fs_statfs(&fs, &sv), 0);
    CHECK_EQ(sv.f_bsize, 4096ul);
    CHECK(sv.f_blocks == (fsblkcnt_t)sb_blocks_count(&fs.sb));
    CHECK(sv.f_bfree == (fsblkcnt_t)sb_free_blocks_count(&fs.sb));
    CHECK(sv.f_ffree == (fsfilcnt_t)le32(fs.sb.s_free_inodes_count));
    CHECK_EQ(sv.f_namemax, 255ul);

    fs_unmount(&fs);
    unlink(img_path);
}

/* Device numbers and timestamps are decoded like the kernel does. */
static void test_stat_devices_and_times(void)
{
    char cmd[512];
    struct fs fs;
    struct stat st;

    CHECK_EQ(build_image(), 0);
    snprintf(cmd, sizeof(cmd),
             "debugfs -w -f - %s >/dev/null 2>&1 <<'EOF'\n"
             "mknod null c 1 3\n"
             "mknod big b 300 1000\n"
             "sif docs/a.txt mtime 0xffffffff\n"
             "sif docs/a.txt mtime_extra 0\n"
             "sif docs/a.txt ctime 1\n"
             "sif docs/a.txt ctime_extra 1\n"
             "EOF",
             img_path);
    CHECK_EQ(system(cmd), 0);

    CHECK_EQ(fs_mount(&fs, img_path, true), 0);
    CHECK_EQ(fs_getattr(&fs, "/null", &st), 0);
    CHECK(S_ISCHR(st.st_mode));
    CHECK_EQ(major(st.st_rdev), 1u);
    CHECK_EQ(minor(st.st_rdev), 3u);
    CHECK_EQ(fs_getattr(&fs, "/big", &st), 0);
    CHECK(S_ISBLK(st.st_mode));
    CHECK_EQ(major(st.st_rdev), 300u);
    /* Major 300 does not fit the old 8-bit encoding, so this tests the new one. */
    CHECK_EQ(minor(st.st_rdev), 1000u);

    /* 0xffffffff is one second before 1970; epoch bits 1 add 2^32 seconds. */
    CHECK_EQ(fs_getattr(&fs, "/docs/a.txt", &st), 0);
    CHECK_EQ(st.st_mtim.tv_sec, (time_t)-1);
    CHECK_EQ(st.st_ctim.tv_sec, (time_t)4294967297ll);
    CHECK_EQ(st.st_rdev, (dev_t)0);
    fs_unmount(&fs);

    /* With i_extra_isize 8 only ctime_extra exists; mtime_extra is not used. */
    snprintf(cmd, sizeof(cmd),
             "debugfs -w -f - %s >/dev/null 2>&1 <<'EOF'\n"
             "sif docs/a.txt extra_isize 8\n"
             "sif docs/a.txt mtime 5\n"
             "sif docs/a.txt mtime_extra 1\n"
             "EOF",
             img_path);
    CHECK_EQ(system(cmd), 0);
    CHECK_EQ(fs_mount(&fs, img_path, true), 0);
    CHECK_EQ(fs_getattr(&fs, "/docs/a.txt", &st), 0);
    CHECK_EQ(st.st_ctim.tv_sec, (time_t)4294967297ll);
    CHECK_EQ(st.st_mtim.tv_sec, (time_t)5);

    fs_unmount(&fs);
    unlink(img_path);
}

static void test_fs_mount_refuses(void)
{
    struct fs fs;
    struct ext4_super_block sb;
    uint32_t incompat = 0;
    int fd = -1;

    CHECK(fs_mount(&fs, "/tmp/does/not/exist.img", true) < 0);

    /* An image whose journal needs recovery cannot be mounted read-only (2.5). */
    CHECK_EQ(build_image(), 0);
    fd = open(img_path, O_RDWR);
    CHECK(fd >= 0);
    if (fd < 0) {
        return;
    }
    CHECK_EQ(pread(fd, &sb, sizeof(sb), 1024), (ssize_t)sizeof(sb));
    incompat = le32(sb.s_feature_incompat);
    set_le32(&sb.s_feature_incompat, incompat | EXT4_FEATURE_INCOMPAT_RECOVER);
    csum_sb_set(&sb);
    CHECK_EQ(pwrite(fd, &sb, sizeof(sb), 1024), (ssize_t)sizeof(sb));
    close(fd);

    CHECK_EQ(fs_mount(&fs, img_path, true), -EROFS);

    /* Writable: recovery runs (the log is empty here) and the mount succeeds. */
    CHECK_EQ(fs_mount(&fs, img_path, false), 0);
    fs_unmount(&fs);
    unlink(img_path);
}

int main(void)
{
    RUN_TEST(test_fsops_read_side);
    RUN_TEST(test_stat_devices_and_times);
    RUN_TEST(test_fs_mount_refuses);
    TEST_SUMMARY();
}
