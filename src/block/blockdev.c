#include "blockdev.h"

#include <fcntl.h>
#include <limits.h>
#include <unistd.h>

static int bdev_transfer_bytes(struct blockdev *dev, uint64_t off, size_t len,
                               void *read_buf, const void *write_buf, bool write)
{
    size_t done = 0;

    if (dev == NULL) {
        return -EINVAL;
    }
    if (dev->fd < 0) {
        return -EBADF;
    }
    if (len > 0 && ((write && write_buf == NULL) || (!write && read_buf == NULL))) {
        return -EINVAL;
    }
    if (write && !dev->writable) {
        return -EROFS;
    }
    if (off > (uint64_t)INT64_MAX || (uint64_t)len > (uint64_t)INT64_MAX - off) {
        return -EOVERFLOW;
    }

    while (done < len) {
        size_t request = len - done;
        off_t current_off = (off_t)(off + (uint64_t)done);
        ssize_t transferred = 0;

        if (request > (size_t)SSIZE_MAX) {
            request = (size_t)SSIZE_MAX;
        }

        if (write) {
            const uint8_t *source = (const uint8_t *)write_buf;
            transferred = pwrite(dev->fd, source + done, request, current_off);
        } else {
            uint8_t *destination = (uint8_t *)read_buf;
            transferred = pread(dev->fd, destination + done, request, current_off);
        }

        if (transferred < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -errno;
        }
        if (transferred == 0) {
            return -EIO;
        }
        done += (size_t)transferred;
    }

    return 0;
}

int bdev_open(struct blockdev *dev, const char *path, bool writable)
{
    int flags = O_CLOEXEC;
    int fd = -1;

    if (dev == NULL || path == NULL) {
        return -EINVAL;
    }

    if (writable) {
        flags |= O_RDWR;
    } else {
        flags |= O_RDONLY;
    }

    fd = open(path, flags);
    if (fd < 0) {
        return -errno;
    }

    dev->fd = fd;
    dev->writable = writable;
    return 0;
}

int bdev_read_bytes(struct blockdev *dev, uint64_t off, size_t len, void *buf)
{
    return bdev_transfer_bytes(dev, off, len, buf, NULL, false);
}

int bdev_read(struct blockdev *dev, uint64_t blk, void *buf)
{
    uint64_t off = 0;

    if (blk > (uint64_t)INT64_MAX / BDEV_BLOCK_SIZE) {
        return -EOVERFLOW;
    }
    off = blk * BDEV_BLOCK_SIZE;
    return bdev_read_bytes(dev, off, BDEV_BLOCK_SIZE, buf);
}

int bdev_write(struct blockdev *dev, uint64_t blk, const void *buf)
{
    uint64_t off = 0;

    if (blk > (uint64_t)INT64_MAX / BDEV_BLOCK_SIZE) {
        return -EOVERFLOW;
    }
    off = blk * BDEV_BLOCK_SIZE;
    return bdev_transfer_bytes(dev, off, BDEV_BLOCK_SIZE, NULL, buf, true);
}

int bdev_flush(struct blockdev *dev)
{
    if (dev == NULL) {
        return -EINVAL;
    }
    if (dev->fd < 0) {
        return -EBADF;
    }
    if (fsync(dev->fd) < 0) {
        return -errno;
    }
    return 0;
}

int bdev_close(struct blockdev *dev)
{
    int fd = -1;

    if (dev == NULL) {
        return -EINVAL;
    }
    if (dev->fd < 0) {
        return -EBADF;
    }

    fd = dev->fd;
    dev->fd = -1;
    dev->writable = false;
    if (close(fd) < 0) {
        return -errno;
    }
    return 0;
}