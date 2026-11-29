#ifndef EXT4FUSE_BYTEORDER_H
#define EXT4FUSE_BYTEORDER_H

#include <stdint.h>

/*
 * Byte-by-byte little-endian and big-endian readers and writers.
 *
 * Conventions (presentation, "Conventions used in the rest of the talk"):
 *   - All ext4 integers are little-endian.
 *   - All JBD2 journal integers are big-endian.
 *   - Never cast unaligned pointers to integer types.
 */

/* Read a little-endian 16-bit integer from a byte buffer. */
static inline uint16_t le16_at(const void *src)
{
    const uint8_t *p = (const uint8_t *)src;
    uint16_t b0 = (uint16_t)p[0];
    uint16_t b1 = (uint16_t)p[1];
    return (uint16_t)(b0 | (b1 << 8));
}

/* Read a little-endian 32-bit integer from a byte buffer. */
static inline uint32_t le32_at(const void *src)
{
    const uint8_t *p = (const uint8_t *)src;
    uint32_t b0 = (uint32_t)p[0];
    uint32_t b1 = (uint32_t)p[1];
    uint32_t b2 = (uint32_t)p[2];
    uint32_t b3 = (uint32_t)p[3];
    return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
}

/* Read a little-endian 64-bit integer from a byte buffer. */
static inline uint64_t le64_at(const void *src)
{
    const uint8_t *p = (const uint8_t *)src;
    uint64_t lo = (uint64_t)le32_at(p);
    uint64_t hi = (uint64_t)le32_at(p + 4);
    return lo | (hi << 32);
}

/* Convert a little-endian 16-bit on-disk field value to host order. */
static inline uint16_t le16(uint16_t raw)
{
    return le16_at(&raw);
}

/* Convert a little-endian 32-bit on-disk field value to host order. */
static inline uint32_t le32(uint32_t raw)
{
    return le32_at(&raw);
}

/* Convert a little-endian 64-bit on-disk field value to host order. */
static inline uint64_t le64(uint64_t raw)
{
    return le64_at(&raw);
}

/* Write a host-order 16-bit integer as little-endian bytes to dst. */
static inline void set_le16(void *dst, uint16_t val)
{
    uint8_t *p = (uint8_t *)dst;
    p[0] = (uint8_t)(val & 0xFFu);
    p[1] = (uint8_t)((val >> 8) & 0xFFu);
}

/* Write a host-order 32-bit integer as little-endian bytes to dst. */
static inline void set_le32(void *dst, uint32_t val)
{
    uint8_t *p = (uint8_t *)dst;
    p[0] = (uint8_t)(val & 0xFFu);
    p[1] = (uint8_t)((val >> 8) & 0xFFu);
    p[2] = (uint8_t)((val >> 16) & 0xFFu);
    p[3] = (uint8_t)((val >> 24) & 0xFFu);
}

/* Write a host-order 64-bit integer as little-endian bytes to dst. */
static inline void set_le64(void *dst, uint64_t val)
{
    uint8_t *p = (uint8_t *)dst;
    set_le32(p, (uint32_t)(val & 0xFFFFFFFFu));
    set_le32(p + 4, (uint32_t)((val >> 32) & 0xFFFFFFFFu));
}

/* Read a big-endian 16-bit integer from a byte buffer. */
static inline uint16_t be16_at(const void *src)
{
    const uint8_t *p = (const uint8_t *)src;
    uint16_t b0 = (uint16_t)p[0];
    uint16_t b1 = (uint16_t)p[1];
    return (uint16_t)((b0 << 8) | b1);
}

/* Read a big-endian 32-bit integer from a byte buffer. */
static inline uint32_t be32_at(const void *src)
{
    const uint8_t *p = (const uint8_t *)src;
    uint32_t b0 = (uint32_t)p[0];
    uint32_t b1 = (uint32_t)p[1];
    uint32_t b2 = (uint32_t)p[2];
    uint32_t b3 = (uint32_t)p[3];
    return (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
}

/* Read a big-endian 64-bit integer from a byte buffer. */
static inline uint64_t be64_at(const void *src)
{
    const uint8_t *p = (const uint8_t *)src;
    uint64_t hi = (uint64_t)be32_at(p);
    uint64_t lo = (uint64_t)be32_at(p + 4);
    return (hi << 32) | lo;
}

/* Convert a big-endian 16-bit on-disk field value to host order. */
static inline uint16_t be16(uint16_t raw)
{
    return be16_at(&raw);
}

/* Convert a big-endian 32-bit on-disk field value to host order. */
static inline uint32_t be32(uint32_t raw)
{
    return be32_at(&raw);
}

/* Convert a big-endian 64-bit on-disk field value to host order. */
static inline uint64_t be64(uint64_t raw)
{
    return be64_at(&raw);
}

/* Write a host-order 16-bit integer as big-endian bytes to dst. */
static inline void set_be16(void *dst, uint16_t val)
{
    uint8_t *p = (uint8_t *)dst;
    p[0] = (uint8_t)((val >> 8) & 0xFFu);
    p[1] = (uint8_t)(val & 0xFFu);
}

/* Write a host-order 32-bit integer as big-endian bytes to dst. */
static inline void set_be32(void *dst, uint32_t val)
{
    uint8_t *p = (uint8_t *)dst;
    p[0] = (uint8_t)((val >> 24) & 0xFFu);
    p[1] = (uint8_t)((val >> 16) & 0xFFu);
    p[2] = (uint8_t)((val >> 8) & 0xFFu);
    p[3] = (uint8_t)(val & 0xFFu);
}

/* Write a host-order 64-bit integer as big-endian bytes to dst. */
static inline void set_be64(void *dst, uint64_t val)
{
    uint8_t *p = (uint8_t *)dst;
    set_be32(p, (uint32_t)((val >> 32) & 0xFFFFFFFFu));
    set_be32(p + 4, (uint32_t)(val & 0xFFFFFFFFu));
}

#endif
