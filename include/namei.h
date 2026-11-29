#ifndef EXT4FUSE_NAMEI_H
#define EXT4FUSE_NAMEI_H

#include "common.h"

/* Longest name of one path component (ext4_dir_entry_2.name_len is one byte). */
#define NAMEI_NAME_MAX 255u

/* Most symbolic links followed while resolving one path (the Linux value, 1.4). */
#define NAMEI_MAX_SYMLINKS 40u

/*
 * Resolve path to an inode number (presentation 1.4, "namei in pseudocode").
 * An absolute path starts at the root (inode 2); a relative path starts at start.
 * Symbolic links in the middle of the path are always followed; the last component
 * is followed only if follow_last is true.
 *
 * fs:          mounted filesystem state.
 * path:        path to resolve, for example "/docs/notes/a.txt".
 * start:       inode number of the directory for relative paths.
 * follow_last: true to follow a symbolic link in the last component.
 * out_ino:     result inode number.
 *
 * Returns 0 on success, or -ENOENT, -ENOTDIR, -ENAMETOOLONG, -ELOOP, -EIO, -ENOMEM.
 */
int namei(struct fs *fs, const char *path, uint32_t start, bool follow_last,
          uint32_t *out_ino);

/*
 * Split path into its parent directory and last component, and resolve the parent.
 * Used by operations that create or remove a name (create, mkdir, unlink, ...).
 *
 * fs:      mounted filesystem state.
 * path:    absolute path, for example "/docs/a.txt".
 * dir_ino: inode number of the parent directory ("/docs").
 * name:    last component ("a.txt"), NUL-terminated; at least NAMEI_NAME_MAX + 1 bytes.
 *
 * Returns 0 on success, or -EINVAL for "/" (no last component), -ENAMETOOLONG,
 * -ENOENT, -ENOTDIR, -ELOOP, -EIO.
 */
int namei_parent(struct fs *fs, const char *path, uint32_t *dir_ino, char *name);

/*
 * Read the target of symbolic link ino (presentation 1.4, "Symbolic links: fast and slow").
 * A fast link keeps the target in i_block; a slow link (EXTENTS flag set) keeps it in
 * one data block. The target is not NUL-terminated on disk; buf is NUL-terminated here.
 *
 * fs:   mounted filesystem state.
 * ino:  inode number of the symbolic link.
 * buf:  output buffer.
 * size: size of buf in bytes; the target is cut to size - 1 bytes if longer.
 *
 * Returns the full target length on success, or -EINVAL (not a symlink), -EIO, -ENOMEM.
 */
int do_readlink(struct fs *fs, uint32_t ino, char *buf, size_t size);

#endif
