#include "byteorder.h"
#include "check.h"
#include "ext4_disk.h"
#include "fs.h"
#include "fsops.h"
#include "super.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char img[64];

static int fresh_image(void)
{
    char cmd[128];
    int fd = -1;

    strcpy(img, "/tmp/test_fsopsw_XXXXXX");
    fd = mkstemp(img);
    if (fd < 0) {
        return -1;
    }
    close(fd);
    snprintf(cmd, sizeof(cmd), "cp tests/images/base.img %s", img);
    return system(cmd);
}

static bool fsck_clean(void)
{
    char cmd[128];

    snprintf(cmd, sizeof(cmd), "e2fsck -fn %s >/dev/null 2>&1", img);
    return system(cmd) == 0;
}

static nlink_t links_of(struct fs *fs, const char *path)
{
    struct stat st;

    CHECK_EQ(fs_getattr(fs, path, &st), 0);
    return st.st_nlink;
}

static void test_create_write_unlink(void)
{
    struct fs fs;
    struct fs_caller who = {1234u, 5678u};
    struct stat st;
    char buf[32];
    uint64_t free_before = 0;
    uint32_t ino = 0;
    uint32_t ino2 = 0;

    CHECK_EQ(fresh_image(), 0);
    CHECK_EQ(fs_mount(&fs, img, false), 0);
    free_before = sb_free_blocks_count(&fs.sb);

    /* create: a regular file owned by the caller, with one link. */
    CHECK_EQ(fs_create(&fs, "/f.txt", 0640u, &who, &ino), 0);
    CHECK_EQ(fs_getattr(&fs, "/f.txt", &st), 0);
    CHECK(S_ISREG(st.st_mode));
    CHECK_EQ(st.st_mode & 07777u, 0640u);
    CHECK_EQ(st.st_uid, (uid_t)1234u);
    CHECK_EQ(st.st_gid, (gid_t)5678u);
    CHECK_EQ(st.st_nlink, (nlink_t)1);
    CHECK_EQ(fs_create(&fs, "/f.txt", 0640u, &who, &ino2), -EEXIST);
    CHECK_EQ(fs_create(&fs, "/missing/f.txt", 0640u, &who, &ino2), -ENOENT);

    /* write and read back; truncate. */
    CHECK_EQ(fs_write(&fs, ino, "0123456789", 10, 0), (ssize_t)10);
    CHECK_EQ(fs_read(&fs, ino, buf, sizeof(buf), 0), (ssize_t)10);
    CHECK(memcmp(buf, "0123456789", 10) == 0);
    CHECK_EQ(fs_truncate(&fs, ino, 4), 0);
    CHECK_EQ(fs_getattr(&fs, "/f.txt", &st), 0);
    CHECK_EQ(st.st_size, (off_t)4);

    /* unlink frees the inode and its block; a directory cannot be unlinked. */
    CHECK_EQ(fs_unlink(&fs, "/f.txt"), 0);
    CHECK_EQ(fs_getattr(&fs, "/f.txt", &st), -ENOENT);
    CHECK(sb_free_blocks_count(&fs.sb) == free_before);
    CHECK_EQ(fs_unlink(&fs, "/lost+found"), -EISDIR);
    CHECK_EQ(fs_unlink(&fs, "/f.txt"), -ENOENT);
    fs_unmount(&fs);

    CHECK(fsck_clean());
    unlink(img);
}

static void test_mkdir_rmdir(void)
{
    struct fs fs;
    struct fs_caller who = {0u, 0u};
    uint32_t ino = 0;
    nlink_t root_links = 0;

    CHECK_EQ(fresh_image(), 0);
    CHECK_EQ(fs_mount(&fs, img, false), 0);
    root_links = links_of(&fs, "/");

    /* mkdir: 2 links for the new directory, +1 for the parent. */
    CHECK_EQ(fs_mkdir(&fs, "/d", 0755u, &who), 0);
    CHECK_EQ(links_of(&fs, "/d"), (nlink_t)2);
    CHECK_EQ(links_of(&fs, "/"), root_links + 1u);
    CHECK_EQ(fs_mkdir(&fs, "/d/e", 0755u, &who), 0);
    CHECK_EQ(links_of(&fs, "/d"), (nlink_t)3);
    CHECK_EQ(fs_mkdir(&fs, "/d", 0755u, &who), -EEXIST);

    /* rmdir: not empty, not a directory, the root. */
    CHECK_EQ(fs_rmdir(&fs, "/d"), -ENOTEMPTY);
    CHECK_EQ(fs_create(&fs, "/d/file", 0644u, &who, &ino), 0);
    CHECK_EQ(fs_rmdir(&fs, "/d/file"), -ENOTDIR);
    CHECK_EQ(fs_rmdir(&fs, "/"), -EBUSY);

    CHECK_EQ(fs_unlink(&fs, "/d/file"), 0);
    CHECK_EQ(fs_rmdir(&fs, "/d/e"), 0);
    CHECK_EQ(links_of(&fs, "/d"), (nlink_t)2);
    CHECK_EQ(fs_rmdir(&fs, "/d"), 0);
    CHECK_EQ(links_of(&fs, "/"), root_links);
    fs_unmount(&fs);

    CHECK(fsck_clean());
    unlink(img);
}

static void test_chmod_chown_utimens(void)
{
    struct fs fs;
    struct fs_caller who = {1000u, 1000u};
    struct timespec times[2];
    struct stat st;
    uint32_t ino = 0;

    CHECK_EQ(fresh_image(), 0);
    CHECK_EQ(fs_mount(&fs, img, false), 0);
    CHECK_EQ(fs_create(&fs, "/f", 0644u, &who, &ino), 0);

    CHECK_EQ(fs_chmod(&fs, "/f", 0600u), 0);
    CHECK_EQ(fs_getattr(&fs, "/f", &st), 0);
    CHECK(S_ISREG(st.st_mode));
    CHECK_EQ(st.st_mode & 07777u, 0600u);

    /* Only the group changes; a uid above 16 bits keeps both halves. */
    CHECK_EQ(fs_chown(&fs, "/f", FS_ID_UNCHANGED, 70000u), 0);
    CHECK_EQ(fs_getattr(&fs, "/f", &st), 0);
    CHECK_EQ(st.st_uid, (uid_t)1000u);
    CHECK_EQ(st.st_gid, (gid_t)70000u);

    /* atime omitted, mtime before 1970 with nanoseconds. */
    times[0].tv_sec = 0;
    times[0].tv_nsec = UTIME_OMIT;
    times[1].tv_sec = -100;
    times[1].tv_nsec = 5000;
    CHECK_EQ(fs_utimens(&fs, "/f", times), 0);
    CHECK_EQ(fs_getattr(&fs, "/f", &st), 0);
    CHECK_EQ(st.st_mtim.tv_sec, (time_t)-100);
    CHECK_EQ(st.st_mtim.tv_nsec, 5000L);
    CHECK(st.st_atim.tv_sec > 1000000000);

    /* After 2038: the epoch bits carry the extra seconds. */
    times[0].tv_sec = 4102444800ll;
    times[0].tv_nsec = 0;
    times[1].tv_nsec = UTIME_OMIT;
    CHECK_EQ(fs_utimens(&fs, "/f", times), 0);
    CHECK_EQ(fs_getattr(&fs, "/f", &st), 0);
    CHECK_EQ(st.st_atim.tv_sec, (time_t)4102444800ll);
    CHECK_EQ(st.st_mtim.tv_sec, (time_t)-100);

    /* UTIME_NOW sets the current time; uid changes, gid stays. */
    times[0].tv_nsec = UTIME_OMIT;
    times[1].tv_nsec = UTIME_NOW;
    CHECK_EQ(fs_utimens(&fs, "/f", times), 0);
    CHECK_EQ(fs_getattr(&fs, "/f", &st), 0);
    CHECK(st.st_mtim.tv_sec > 1000000000);
    CHECK_EQ(st.st_atim.tv_sec, (time_t)4102444800ll);
    CHECK_EQ(fs_chown(&fs, "/f", 2000u, FS_ID_UNCHANGED), 0);
    CHECK_EQ(fs_getattr(&fs, "/f", &st), 0);
    CHECK_EQ(st.st_uid, (uid_t)2000u);
    CHECK_EQ(st.st_gid, (gid_t)70000u);

    /* Bad nanoseconds are refused; seconds beyond 2446 are clamped. */
    times[0].tv_nsec = 1000000000L;
    CHECK_EQ(fs_utimens(&fs, "/f", times), -EINVAL);
    times[0].tv_sec = 99999999999ll;
    times[0].tv_nsec = 0;
    times[1].tv_nsec = UTIME_OMIT;
    CHECK_EQ(fs_utimens(&fs, "/f", times), 0);
    CHECK_EQ(fs_getattr(&fs, "/f", &st), 0);
    CHECK_EQ(st.st_atim.tv_sec, (time_t)(17179869184ll - 2147483648ll - 1ll));

    /* A symlink in the last component is changed itself, not its target. */
    CHECK_EQ(fs_symlink(&fs, "f", "/l", &who), 0);
    CHECK_EQ(fs_chown(&fs, "/l", 3000u, FS_ID_UNCHANGED), 0);
    times[0].tv_nsec = UTIME_OMIT;
    times[1].tv_sec = 123456789;
    times[1].tv_nsec = 0;
    CHECK_EQ(fs_utimens(&fs, "/l", times), 0);
    CHECK_EQ(fs_getattr(&fs, "/l", &st), 0);
    CHECK(S_ISLNK(st.st_mode));
    CHECK_EQ(st.st_uid, (uid_t)3000u);
    CHECK_EQ(st.st_mtim.tv_sec, (time_t)123456789);
    CHECK_EQ(fs_getattr(&fs, "/f", &st), 0);
    CHECK_EQ(st.st_uid, (uid_t)2000u);
    CHECK(st.st_mtim.tv_sec != (time_t)123456789);

    CHECK_EQ(fs_chmod(&fs, "/missing", 0600u), -ENOENT);
    fs_unmount(&fs);
    CHECK(fsck_clean());
    unlink(img);
}

int main(void)
{
    RUN_TEST(test_create_write_unlink);
    RUN_TEST(test_mkdir_rmdir);
    RUN_TEST(test_chmod_chown_utimens);
    TEST_SUMMARY();
}
