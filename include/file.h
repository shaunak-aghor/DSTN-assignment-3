#ifndef EXT4FUSE_FILE_H
#define EXT4FUSE_FILE_H

#include "common.h"

#include <sys/types.h>

/*
 * Read up to size bytes from inode ino starting at byte offset off into buf.
 * Unmapped extents (holes) and unwritten extents are read as zeros.
 * Stops at the file's logical size (i_size).
 *
 * fs:   mounted filesystem state.
 * ino:  1-based inode number.
 * buf:  destination buffer of at least size bytes.
 * size: maximum number of bytes to read.
 * off:  starting byte offset in the file.
 *
 * Returns the number of bytes read (>= 0) or a negative errno on failure
 * (-EFBIG if the range goes past logical block 2^32 - 1).
 */
ssize_t file_read(struct fs *fs, uint32_t ino, void *buf, size_t size, uint64_t off);

/*
 * Write size bytes from buf at byte offset off of inode ino (presentation 1.3,
 * "Writing: map, or allocate and insert an extent"). Unmapped blocks are
 * allocated near the goal (the block after the previous extent, or the start of
 * the inode's group) and inserted as extents; parts of new blocks that are not
 * written are zero. i_size grows if needed; mtime and ctime are set.
 *
 * Returns the number of bytes written, or a negative errno (-ENOSPC, -EFBIG, -EIO,
 * -EOPNOTSUPP when the write starts in an unwritten (preallocated) extent, which we
 * do not convert). A write that fails after some bytes returns that shorter count.
 */
ssize_t file_write(struct fs *fs, uint32_t ino, const void *buf, size_t size, uint64_t off);

/*
 * Set the size of inode ino to new_size (presentation 1.3, truncate).
 * Shrinking frees the blocks after the new end and zeroes the tail of the last
 * block; growing allocates nothing (the new range is a hole). Both set i_size,
 * mtime and ctime.
 *
 * Returns 0 or a negative errno.
 */
int file_truncate(struct fs *fs, uint32_t ino, uint64_t new_size);

/*
 * Release inode ino completely: free all its blocks (ext_remove_from 0), set its
 * link count and size to 0, and free the inode (presentation 1.4: when the link
 * count reaches 0, "the inode and its blocks are freed").
 * is_dir: true for a directory (the group's directory count goes down).
 */
int file_release(struct fs *fs, uint32_t ino, bool is_dir);

#endif
