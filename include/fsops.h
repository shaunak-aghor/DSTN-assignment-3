#ifndef EXT4FUSE_FSOPS_H
#define EXT4FUSE_FSOPS_H

#include "common.h"

#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>

/*
 * POSIX-level operations used by the FUSE glue (src/fuse/fuse_ops.c).
 * Paths are absolute paths inside the file system, as FUSE passes them.
 * Every function returns 0 (or a byte count) on success and -errno on failure.
 */

/*
 * Callback for fs_readdir, called once per directory entry.
 * Returns 0 to continue, or non-zero to stop (for example when the FUSE buffer is full).
 */
typedef int (*fs_fill_dir_cb)(void *arg, const char *name, uint32_t ino, uint8_t file_type);

/*
 * Fill st for path, without following a symbolic link in the last component (lstat).
 * fs: mounted filesystem. path: absolute path. st: output.
 */
int fs_getattr(struct fs *fs, const char *path, struct stat *st);

/*
 * Fill st from inode ino (used by fs_getattr and by callers that know the inode).
 * fs: mounted filesystem. ino: inode number. st: output.
 */
int fs_stat_ino(struct fs *fs, uint32_t ino, struct stat *st);

/*
 * Call fill for every entry of directory path, including "." and "..".
 * fs: mounted filesystem. path: absolute path of a directory. fill, arg: callback.
 */
int fs_readdir(struct fs *fs, const char *path, fs_fill_dir_cb fill, void *arg);

/*
 * Resolve directory path for opendir and return its inode number in *ino.
 * Returns 0, -ENOTDIR if path is not a directory, or another negative errno.
 */
int fs_opendir(struct fs *fs, const char *path, uint32_t *ino);

/*
 * Like fs_readdir, for directory inode ino (an open directory handle).
 */
int fs_readdir_ino(struct fs *fs, uint32_t ino, fs_fill_dir_cb fill, void *arg);

/*
 * Resolve path for open() and return its inode number in *ino.
 * Directories cannot be opened with open() here (-EISDIR).
 * fs: mounted filesystem. path: absolute path. ino: output.
 */
int fs_open(struct fs *fs, const char *path, uint32_t *ino);

/*
 * Read up to size bytes at offset off of inode ino (an open file).
 * Returns the number of bytes read, 0 at end of file, or -errno.
 */
ssize_t fs_read(struct fs *fs, uint32_t ino, char *buf, size_t size, off_t off);

/*
 * Copy the target of symbolic link path into buf as a NUL-terminated string,
 * cut to size - 1 bytes if it is longer (FUSE readlink semantics).
 */
int fs_readlink(struct fs *fs, const char *path, char *buf, size_t size);

/*
 * Fill st with block and inode counts from the superblock (df).
 */
int fs_statfs(struct fs *fs, struct statvfs *st);

/* The calling user, taken from the FUSE request; new inodes belong to them. */
struct fs_caller {
    uint32_t uid;
    uint32_t gid;
};

/*
 * Create a regular file (open with O_CREAT): allocate an inode in the parent's
 * group, fill it (mode, owner, times, one link, empty extent tree) and add its
 * name to the parent directory. ino: output, the new inode number.
 * Returns 0, -EEXIST, -ENOENT/-ENOTDIR for a bad parent, -ENOSPC, ...
 */
int fs_create(struct fs *fs, const char *path, uint32_t mode, const struct fs_caller *who,
              uint32_t *ino);

/*
 * Create a directory: a new inode with "." and "..", two links ("." and the entry
 * in the parent), and one more link for the parent ("..") (1.4).
 */
int fs_mkdir(struct fs *fs, const char *path, uint32_t mode, const struct fs_caller *who);

/*
 * Remove a name that is not a directory. The link count goes down by one; at 0 the
 * blocks and the inode are freed (presentation 1.4, "unlink").
 * Returns 0, -ENOENT, -EISDIR, ...
 */
int fs_unlink(struct fs *fs, const char *path);

/*
 * Remove an empty directory: its entry, its blocks and its inode; the parent loses
 * the link from "..". Returns 0, -ENOTEMPTY, -ENOTDIR, -EBUSY for "/", ...
 */
int fs_rmdir(struct fs *fs, const char *path);

/*
 * Write size bytes at offset off of the open file ino.
 * Returns the number of bytes written or -errno.
 */
ssize_t fs_write(struct fs *fs, uint32_t ino, const char *buf, size_t size, off_t off);

/*
 * Set the size of file ino (truncate and open with O_TRUNC).
 */
int fs_truncate(struct fs *fs, uint32_t ino, off_t size);

/*
 * Hard link: new_path becomes another name of existing_path (presentation 1.4).
 */
int fs_link(struct fs *fs, const char *existing_path, const char *new_path);

/*
 * Symbolic link link_path -> target, owned by the caller (presentation 1.4).
 */
int fs_symlink(struct fs *fs, const char *target, const char *link_path,
               const struct fs_caller *who);

/*
 * rename(2) from FUSE; flags as RENAME_NOREPLACE / RENAME_EXCHANGE.
 */
int fs_rename(struct fs *fs, const char *old_path, const char *new_path, uint32_t flags);

/* "Do not change this id" for fs_chown, like (uid_t)-1 in chown(2). */
#define FS_ID_UNCHANGED 0xFFFFFFFFu

/*
 * Change the permission bits of path (the file type stays); sets ctime.
 * A symbolic link in the last component is not followed.
 */
int fs_chmod(struct fs *fs, const char *path, uint32_t mode);

/*
 * Change the owner and/or group of path; FS_ID_UNCHANGED leaves one as it is.
 * Sets ctime. A symbolic link in the last component is not followed.
 */
int fs_chown(struct fs *fs, const char *path, uint32_t uid, uint32_t gid);

/*
 * Set the access and modification times of path: times[0] is atime, times[1] is
 * mtime; tv_nsec UTIME_NOW means "now", UTIME_OMIT means "leave unchanged".
 * ctime is set to now. Seconds outside the ext4 range (1901 to 2446) are clamped,
 * as Linux does; a tv_nsec outside 0..999999999 gives -EINVAL.
 */
int fs_utimens(struct fs *fs, const char *path, const struct timespec times[2]);

/*
 * Record that FUSE opened inode ino (open, create). Returns 0, or -ENOMEM: then the
 * open must fail, or a later unlink would free the inode under the open handle.
 */
int fs_file_opened(struct fs *fs, uint32_t ino);

/*
 * FUSE released an open file. At the last close of a file whose last name was
 * removed, the inode leaves the orphan list and is freed (2.5).
 */
int fs_release(struct fs *fs, uint32_t ino);

#endif
