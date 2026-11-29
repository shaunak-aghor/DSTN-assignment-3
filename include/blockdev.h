#ifndef EXT4FUSE_BLOCKDEV_H
#define EXT4FUSE_BLOCKDEV_H

#include "common.h"

#define BDEV_BLOCK_SIZE 4096u

struct blockdev {
    int fd;
    bool writable;
};

/* Open path read-only or read-write into dev; return 0 or a negative errno. */
int bdev_open(struct blockdev *dev, const char *path, bool writable);

/* Read one 4096-byte block; a short read returns -EIO. */
int bdev_read(struct blockdev *dev, uint64_t blk, void *buf);

/* Write one 4096-byte block; a short write returns -EIO. */
int bdev_write(struct blockdev *dev, uint64_t blk, const void *buf);

/* Read len bytes starting at byte offset off; a short read returns -EIO. */
int bdev_read_bytes(struct blockdev *dev, uint64_t off, size_t len, void *buf);

/* Flush pending writes to storage; return 0 or a negative errno. */
int bdev_flush(struct blockdev *dev);

/* Close dev; return 0 or a negative errno. */
int bdev_close(struct blockdev *dev);

#endif