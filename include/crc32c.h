#ifndef EXT4FUSE_CRC32C_H
#define EXT4FUSE_CRC32C_H

#include <stddef.h>
#include <stdint.h>

// compute the ext4-style CRC32C (Castagnoli
uint32_t crc32c(uint32_t seed, const void *buf, size_t len);

#endif
