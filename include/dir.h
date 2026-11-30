#ifndef EXT4FUSE_DIR_H
#define EXT4FUSE_DIR_H

#include "common.h"
#include "ext4_disk.h"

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

/* Longest entry name: name_len is one byte (1.4). */
#define DIR_NAME_MAX 255u

/*
 * Directory entry type (EXT4_FT_*) for an inode mode (S_IFREG, S_IFDIR, ...).
 */
uint8_t dir_file_type(uint16_t mode);

/*
 * Add the entry (name -> ino) to directory dir_ino (presentation 1.4, "Insertion in
 * pseudocode"): reuse an unused entry or split the slack of an existing entry; if no
 * block has room, append a new block to the directory. Updates the directory's
 * mtime and ctime. Link counts are the caller's job.
 *
 * Returns 0, -EEXIST if the name exists, -ENAMETOOLONG, -EINVAL for an empty name
 * or a name with '/', -ENOSPC, or -EIO.
 */
int dir_add(struct fs *fs, uint32_t dir_ino, const char *name, uint32_t ino,
            uint8_t file_type);

/*
 * Remove the entry name from directory dir_ino (presentation 1.4, "Removal in
 * pseudocode"): its space joins the previous entry, or, for the first entry of a
 * block, its inode number becomes 0. Updates the directory's mtime and ctime.
 *
 * removed_ino: output, the inode number the entry pointed to (for the link count).
 * Returns 0, -ENOENT, or another negative errno.
 */
int dir_remove(struct fs *fs, uint32_t dir_ino, const char *name, uint32_t *removed_ino);

/*
 * Give a new, empty directory its first block with "." (dir_ino) and ".." (parent_ino).
 * dir is the directory's inode in memory with an empty extent tree; its size and
 * i_blocks are updated here and the caller writes it.
 * Returns 0 or a negative errno.
 */
int dir_init(struct fs *fs, uint32_t dir_ino, struct ext4_inode *dir, uint32_t parent_ino);

/*
 * Return 1 if directory dir_ino contains only "." and "..", 0 if it has other
 * entries, or a negative errno.
 */
int dir_is_empty(struct fs *fs, uint32_t dir_ino);

/*
 * Point the ".." entry of directory dir_ino to new_parent (used by rename when a
 * directory moves to another parent). ".." is the second entry of the first block.
 * Returns 0 or a negative errno.
 */
int dir_set_dotdot(struct fs *fs, uint32_t dir_ino, uint32_t new_parent);

#endif
