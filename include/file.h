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

#endif
