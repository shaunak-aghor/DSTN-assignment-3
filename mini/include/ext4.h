#ifndef EXT4_H
#define EXT4_H

/* On-disk constants, field helpers and the shared file system state. */

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define BS 4096
#define ISIZE 256
#define ROOT_INO 2
#define JOURNAL_INO 8
#define EXTENTS_FL 0x80000
#define MAX_TX 200

/* Little-endian field access at a byte offset. */
static inline uint32_t r32(const void *p, int off) { uint32_t v; memcpy(&v, (const uint8_t *)p + off, 4); return v; }
static inline uint16_t r16(const void *p, int off) { uint16_t v; memcpy(&v, (const uint8_t *)p + off, 2); return v; }
static inline void w32(void *p, int off, uint32_t v) { memcpy((uint8_t *)p + off, &v, 4); }
static inline void w16(void *p, int off, uint16_t v) { memcpy((uint8_t *)p + off, &v, 2); }

/* Big-endian field access, used by the journal. */
static inline uint32_t rb32(const void *p, int off) { return __builtin_bswap32(r32(p, off)); }
static inline void wb32(void *p, int off, uint32_t v) { w32(p, off, __builtin_bswap32(v)); }

struct fs {
    int fd;
    uint8_t sb[1024];
    uint8_t gdt[BS];
    uint32_t groups, bpg, ipg, seed;
    uint8_t jinode[ISIZE];
    uint8_t jsb[BS];
    uint32_t jfirst, tid, jseed;
    int ntx;
    uint32_t txblk[MAX_TX];
    uint8_t *txdata[MAX_TX];
};
extern struct fs F;

#endif
