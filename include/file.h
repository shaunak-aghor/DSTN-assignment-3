#ifndef EXT4FUSE_FILE_H
#define EXT4FUSE_FILE_H

#include "common.h"

#include <sys/types.h>

/* Read up to size bytes from inode ino starting at byte offest off into buf */
ssize_t file_read(struct fs *fs, uint32_t ino, void *buf, size_t size, uint64_t off);

/* write size bytes from buf at byte offset off of inode ino (map */
ssize_t file_write(struct fs *fs, uint32_t ino, const void *buf, size_t size, uint64_t off);

/* Set the size of inode ino to new_size */
int file_truncate(struct fs *fs, uint32_t ino, uint64_t new_size);

/* Release inode ino completely */
int file_release(struct fs *fs, uint32_t ino, bool is_dir);

#endif
