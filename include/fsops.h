#ifndef EXT4FUSE_FSOPS_H
#define EXT4FUSE_FSOPS_H

#include "common.h"

#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>

/* POSIX-level operations used by the FUSE glue (src/fuse/fuse_ops.c) */

/* callback for fs_readdir, called once per directory entry */
typedef int (*fs_fill_dir_cb)(void *arg, const char *name, uint32_t ino, uint8_t file_type);

/* Fill st for path, without following a symbolic link in the last component (lstat). */
int fs_getattr(struct fs *fs, const char *path, struct stat *st);

/* Fill st from inode ino (used by fs_getattr and by callers that know the inode). */
int fs_stat_ino(struct fs *fs, uint32_t ino, struct stat *st);

/* Call fill for every entry of directory path, including "." and "..". */
int fs_readdir(struct fs *fs, const char *path, fs_fill_dir_cb fill, void *arg);

/* Resolve directory path for opendir and return its inode number in *ino */
int fs_opendir(struct fs *fs, const char *path, uint32_t *ino);

/* Like fs_readdir, for directory inode ino (an open directory handle). */
int fs_readdir_ino(struct fs *fs, uint32_t ino, fs_fill_dir_cb fill, void *arg);

/* resolve path for open() and return its inode number in *ino */
int fs_open(struct fs *fs, const char *path, uint32_t *ino);

/* read up to size bytes at offset off of inode ino (an open file) */
ssize_t fs_read(struct fs *fs, uint32_t ino, char *buf, size_t size, off_t off);

/* Copy the target of symbolic link path into buf as a NUL-terminated string */
int fs_readlink(struct fs *fs, const char *path, char *buf, size_t size);

/* Fill st with block and inode counts from the superblock (df). */
int fs_statfs(struct fs *fs, struct statvfs *st);

/* The calling user, taken from the FUSE request; new inodes belong to them. */
struct fs_caller {
    uint32_t uid;
    uint32_t gid;
};

/* create a regular file (open with O_CREAT) */
int fs_create(struct fs *fs, const char *path, uint32_t mode, const struct fs_caller *who,
              uint32_t *ino);

/* Create a directory: a new inode with "." and ".." */
int fs_mkdir(struct fs *fs, const char *path, uint32_t mode, const struct fs_caller *who);

/* Remove a name that is not a directory */
int fs_unlink(struct fs *fs, const char *path);

/* remove an empty directory: its entry, its blocks and its inode */
int fs_rmdir(struct fs *fs, const char *path);

/* Write size bytes at offset off of the open file ino */
ssize_t fs_write(struct fs *fs, uint32_t ino, const char *buf, size_t size, off_t off);

/* Set the size of file ino (truncate and open with O_TRUNC). */
int fs_truncate(struct fs *fs, uint32_t ino, off_t size);

/* Hard link: new_path becomes another name of existing_path. */
int fs_link(struct fs *fs, const char *existing_path, const char *new_path);

/* Symbolic link link_path -> target, owned by the caller. */
int fs_symlink(struct fs *fs, const char *target, const char *link_path,
               const struct fs_caller *who);

/* rename(2) from FUSE; flags as RENAME_NOREPLACE / RENAME_EXCHANGE. */
int fs_rename(struct fs *fs, const char *old_path, const char *new_path, uint32_t flags);

/* "Do not change this id" for fs_chown, like (uid_t)-1 in chown(2). */
#define FS_ID_UNCHANGED 0xFFFFFFFFu

/* change the permission bits of path (the file type stays); sets ctime */
int fs_chmod(struct fs *fs, const char *path, uint32_t mode);

/* change the owner and/or group of path; FS_ID_UNCHANGED leaves one as it */
int fs_chown(struct fs *fs, const char *path, uint32_t uid, uint32_t gid);

/* set the access and modification times of path: times[0] is atime, times[1] is mtime */
int fs_utimens(struct fs *fs, const char *path, const struct timespec times[2]);

/* record that FUSE opened inode ino (open, create) */
int fs_file_opened(struct fs *fs, uint32_t ino);

/* FUSE released an open file */
int fs_release(struct fs *fs, uint32_t ino);

#endif
