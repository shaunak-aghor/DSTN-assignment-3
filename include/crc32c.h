#ifndef EXT4FUSE_CRC32C_H
#define EXT4FUSE_CRC32C_H

#include <stddef.h>
#include <stdint.h>

/*
 * Compute the ext4-style CRC32C (Castagnoli, reflected polynomial 0x82F63B78)
 * over len bytes of buf starting from seed, with no final bitwise inversion.
 *
 * seed: initial CRC state (for example ~0U or a chained seed).
 * buf:  input byte buffer.
 * len:  number of bytes in buf.
 *
 * Returns the updated CRC32C value.
 */
uint32_t crc32c(uint32_t seed, const void *buf, size_t len);

#endif
