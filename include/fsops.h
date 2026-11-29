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

#endif
