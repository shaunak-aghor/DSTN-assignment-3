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
 * True if path ends with '/' after at least one component, for example "docs/" or
 * "/lnk//". Such a path must name a directory (path_resolution(7)), so link and
 * symlink cannot create it.
 */
bool namei_has_trailing_slash(const char *path);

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

/* A file can have at most this many hard links (i_links_count is 16 bits; 1.4). */
#define NAMEI_MAX_LINKS 65000u

/*
 * Make new_path a second name of existing_path (presentation 1.4, "link"):
 * add a directory entry with the same inode number and increase i_links_count.
 * The last component of existing_path is not followed. Directories cannot get
 * hard links (-EPERM).
 * Returns 0, -EEXIST, -ENOENT, -EPERM, -EMLINK, or another negative errno.
 */
int do_link(struct fs *fs, const char *existing_path, const char *new_path);

/*
 * Create the symbolic link link_path with the given target (presentation 1.4,
 * "symlink"): a target shorter than 60 bytes is stored in i_block (fast link),
 * a longer one in one data block mapped by an extent (slow link).
 * uid, gid: owner of the new link.
 * Returns 0, -EEXIST, -ENAMETOOLONG (target of a block or more), -ENOSPC, ...
 */
int do_symlink(struct fs *fs, const char *target, const char *link_path, uint32_t uid,
               uint32_t gid);

/* rename flags (the values of RENAME_NOREPLACE and RENAME_EXCHANGE in Linux). */
#define NAMEI_RENAME_NOREPLACE 1u
#define NAMEI_RENAME_EXCHANGE 2u

/*
 * Rename old_path to new_path. The presentation has no rename algorithm, so this
 * follows POSIX rename(2), built from the operations of 1.4:
 *   - an existing new_path is replaced: a file by a non-directory, an empty
 *     directory by a directory (-EISDIR, -ENOTDIR, -ENOTEMPTY otherwise);
 *   - a directory cannot move into itself or below itself (-EINVAL);
 *   - two names of the same inode: nothing happens;
 *   - a directory that changes parent gets a new "..", and both parents' link
 *     counts change by one.
 * flags: 0 or NAMEI_RENAME_NOREPLACE (-EEXIST if new_path exists);
 * NAMEI_RENAME_EXCHANGE is not supported (-EINVAL).
 */
int do_rename(struct fs *fs, const char *old_path, const char *new_path, uint32_t flags);

#endif
