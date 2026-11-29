#ifndef EXT4FUSE_DIR_H
#define EXT4FUSE_DIR_H

#include "common.h"

/*
 * Callback invoked by dir_iterate() for each active entry in a directory.
 * ino:       inode number of the entry.
 * file_type: EXT4_FT_* type byte.
 * name:      NUL-terminated entry name.
 * name_len:  length of name in bytes.
 * arg:       caller-supplied context pointer.
 * Returning 0 continues iteration; any non-zero value stops and is returned.
 */
typedef int (*dir_iter_cb)(uint32_t ino, uint8_t file_type, const char *name,
                           size_t name_len, void *arg);

/*
 * Iterate over all active entries in directory dir_ino, verifying block checksums
 * and entry record lengths.
 *
 * fs:      mounted filesystem state.
 * dir_ino: 1-based inode number of the directory.
 * cb:      callback invoked for each non-zero inode entry.
 * arg:     opaque pointer passed to cb.
 *
 * Returns 0 on completion, the non-zero value returned by cb, or a negative errno.
 */
int dir_iterate(struct fs *fs, uint32_t dir_ino, dir_iter_cb cb, void *arg);

/*
 * Look up name in directory dir_ino and store its inode number in *out_ino.
 *
 * fs:      mounted filesystem state.
 * dir_ino: 1-based inode number of the directory.
 * name:    entry name to look up.
 * out_ino: output inode number on success.
 *
 * Returns 0 on success, -ENOENT if not found, or another negative errno on error.
 */
int dir_lookup(struct fs *fs, uint32_t dir_ino, const char *name, uint32_t *out_ino);

#endif
