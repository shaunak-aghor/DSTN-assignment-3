#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "disk.h"
#include "journal.h"

struct fs F;

/* CRC32C (Castagnoli), bit by bit, without the final inversion (as ext4 uses it). */
uint32_t crc32c(uint32_t crc, const void *buf, size_t len)
{
    const uint8_t *p = buf;

    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0x82F63B78u & (0u - (crc & 1u)));
    }
    return crc;
}

/* Read one block from the image. */
int bread(uint32_t blk, void *buf)
{
    if (pread(F.fd, buf, BS, (off_t)blk * BS) != BS)
        return -EIO;
    return 0;
}

/* Write one block to the image. */
int bwrite(uint32_t blk, const void *buf)
{
    if (pwrite(F.fd, buf, BS, (off_t)blk * BS) != BS)
        return -EIO;
    return 0;
}

/* Pointer to the 32-byte descriptor of group g. */
uint8_t *gd(uint32_t g)
{
    return F.gdt + g * 32;
}

/* Superblock checksum: CRC32C of everything before the checksum field. */
void sb_csum(void)
{
    w32(F.sb, 0x3FC, crc32c(~0u, F.sb, 0x3FC));
}

/* Group descriptor checksum: low 16 bits of CRC32C(seed, group number, descriptor). */
void gd_csum(uint32_t g)
{
    uint8_t *d = gd(g);
    uint32_t crc;

    w16(d, 30, 0);
    crc = crc32c(F.seed, &g, 4);
    crc = crc32c(crc, d, 32);
    w16(d, 30, crc & 0xFFFF);
}

static int sb_ok(const uint8_t *sb)
{
    return r16(sb, 56) == 0xEF53 && r32(sb, 0x3FC) == crc32c(~0u, sb, 0x3FC);
}

/* Copy the backup superblock of group 1 over the damaged primary one. */
static int restore_sb(void)
{
    uint32_t sizes[3] = {8192, 16384, 32768};

    for (int i = 0; i < 3; i++) {
        if (pread(F.fd, F.sb, 1024, (off_t)sizes[i] * BS) != 1024)
            continue;
        if (sb_ok(F.sb) && r16(F.sb, 90) == 1) {
            w16(F.sb, 90, 0);
            return 1;
        }
    }
    return 0;
}

/* Read the superblock and the group descriptors again from the image. */
void reload_meta(void)
{
    if (pread(F.fd, F.sb, 1024, 1024) != 1024)
        return;
    bread(1, F.gdt);
}

static void write_sb(void)
{
    sb_csum();
    if (pwrite(F.fd, F.sb, 1024, 1024) != 1024)
        return;
    fsync(F.fd);
}

/* Open the image and load the superblock and descriptors; restore a damaged superblock. */
int fs_load(const char *path, int writable)
{
    int restored = 0;

    F.fd = open(path, writable ? O_RDWR : O_RDONLY);
    if (F.fd < 0)
        return -errno;
    if (pread(F.fd, F.sb, 1024, 1024) != 1024)
        return -EIO;
    if (!sb_ok(F.sb)) {
        fprintf(stderr, "superblock: bad magic number or checksum, looking for a backup\n");
        if (!writable || !restore_sb())
            return -EIO;
        restored = 1;
    }
    F.bpg = r32(F.sb, 32);
    F.ipg = r32(F.sb, 40);
    F.groups = (r32(F.sb, 4) + F.bpg - 1) / F.bpg;
    F.seed = crc32c(~0u, F.sb + 104, 16);
    bread(1, F.gdt);
    if (restored) {
        /* The backup's free counts are old: sum them from the descriptors. */
        uint32_t blocks = 0, inodes = 0;
        for (uint32_t g = 0; g < F.groups; g++) {
            blocks += r16(gd(g), 12);
            inodes += r16(gd(g), 14);
        }
        w32(F.sb, 12, blocks);
        w32(F.sb, 16, inodes);
        write_sb();
        fprintf(stderr, "superblock restored from the backup in group 1\n");
    }
    fprintf(stderr, "superblock: magic 0xEF53 found, checksum ok, %u blocks, %u groups, %u free blocks, %u free inodes\n",
            r32(F.sb, 4), F.groups, r32(F.sb, 12), r32(F.sb, 16));
    return 0;
}

/* Mount sequence: superblock, descriptors, journal recovery, then mark as mounted. */
int fs_open(const char *path)
{
    int rc = fs_load(path, 1);

    if (rc < 0)
        return rc;
    rc = jnl_open();
    if (rc < 0)
        return rc;
    w32(F.sb, 96, r32(F.sb, 96) | 0x4);
    write_sb();
    fprintf(stderr, "mount: ready\n");
    return 0;
}

/* Clean unmount: clear the "needs recovery" flag. */
void fs_close(void)
{
    w32(F.sb, 96, r32(F.sb, 96) & ~0x4u);
    write_sb();
    close(F.fd);
    fprintf(stderr, "unmount: image closed cleanly\n");
}

/* Seed for inode and directory checksums: CRC32C(seed, inode number, generation). */
uint32_t inode_seed(uint32_t ino, const uint8_t *in)
{
    uint32_t gen = r32(in, 100);
    uint32_t crc = crc32c(F.seed, &ino, 4);

    return crc32c(crc, &gen, 4);
}

/* Block and offset of an inode in the inode table. */
static void ipos(uint32_t ino, uint32_t *blk, uint32_t *off)
{
    uint32_t g = (ino - 1) / F.ipg;
    uint32_t i = (ino - 1) % F.ipg;

    *blk = r32(gd(g), 8) + i * ISIZE / BS;
    *off = (i * ISIZE) % BS;
}

/* Read inode ino into in (ISIZE bytes). */
int iread(uint32_t ino, uint8_t *in)
{
    uint8_t blk[BS];
    uint32_t b, off;

    ipos(ino, &b, &off);
    if (mread(b, blk) < 0)
        return -EIO;
    memcpy(in, blk + off, ISIZE);
    return 0;
}

/* Set the inode checksum and write inode ino. */
int iwrite(uint32_t ino, uint8_t *in)
{
    uint8_t blk[BS];
    uint32_t b, off, crc;

    w16(in, 0x7C, 0);
    w16(in, 0x82, 0);
    crc = crc32c(inode_seed(ino, in), in, ISIZE);
    w16(in, 0x7C, crc & 0xFFFF);
    w16(in, 0x82, crc >> 16);
    ipos(ino, &b, &off);
    mread(b, blk);
    memcpy(blk + off, in, ISIZE);
    return mwrite(b, blk);
}

static int is_power(uint32_t g, uint32_t base)
{
    uint32_t p = base;

    while (p < g)
        p *= base;
    return p == g;
}

/* Groups 0, 1 and powers of 3, 5, 7 hold a superblock backup (sparse_super). */
static int has_super(uint32_t g)
{
    return g <= 1 || is_power(g, 3) || is_power(g, 5) || is_power(g, 7);
}

static uint32_t group_blocks(uint32_t g)
{
    uint32_t left = r32(F.sb, 4) - g * F.bpg;

    return left < F.bpg ? left : F.bpg;
}

static void set_bit(uint8_t *bm, uint32_t i)
{
    bm[i / 8] |= (uint8_t)(1u << (i % 8));
}

/* Load a block (inodes = 0) or inode (inodes = 1) bitmap; build it if the group is UNINIT. */
void load_bitmap(uint32_t g, int inodes, uint8_t *buf)
{
    uint8_t *d = gd(g);
    uint32_t first = g * F.bpg;
    uint32_t nbits = inodes ? F.ipg : group_blocks(g);

    if (!(r16(d, 18) & (inodes ? 1 : 2))) {
        mread(r32(d, inodes ? 4 : 0), buf);
        return;
    }
    memset(buf, 0, BS);
    if (!inodes) {
        /* Mark the superblock backup, descriptors, bitmaps and inode table as used. */
        if (has_super(g)) {
            set_bit(buf, 0);
            set_bit(buf, 1);
        }
        set_bit(buf, r32(d, 0) - first);
        set_bit(buf, r32(d, 4) - first);
        for (uint32_t i = 0; i < F.ipg * ISIZE / BS; i++)
            set_bit(buf, r32(d, 8) - first + i);
    }
    for (uint32_t i = nbits; i < BS * 8; i++)
        set_bit(buf, i);
}

/* Write a bitmap, set its checksum in the descriptor and clear the UNINIT flag. */
static void store_bitmap(uint32_t g, int inodes, uint8_t *buf)
{
    uint8_t *d = gd(g);
    uint32_t len = (inodes ? F.ipg : F.bpg) / 8;

    mwrite(r32(d, inodes ? 4 : 0), buf);
    w16(d, inodes ? 26 : 24, crc32c(F.seed, buf, len) & 0xFFFF);
    w16(d, 18, r16(d, 18) & ~(inodes ? 1 : 2));
}

/* Allocate one block, searching from goal; returns 0 if the disk is full. */
uint32_t balloc(uint32_t goal)
{
    uint8_t buf[BS];
    uint32_t g0 = goal / F.bpg;

    if (g0 >= F.groups)
        g0 = 0;
    for (uint32_t k = 0; k < F.groups; k++) {
        uint32_t g = (g0 + k) % F.groups;
        uint32_t n = group_blocks(g);
        uint32_t start = k == 0 ? goal % F.bpg : 0;
        uint8_t *d = gd(g);

        if (r16(d, 12) == 0)
            continue;
        load_bitmap(g, 0, buf);
        for (uint32_t i = 0; i < n; i++) {
            uint32_t b = (start + i) % n;
            if (buf[b / 8] & (1u << (b % 8)))
                continue;
            set_bit(buf, b);
            store_bitmap(g, 0, buf);
            w16(d, 12, r16(d, 12) - 1);
            w32(F.sb, 12, r32(F.sb, 12) - 1);
            return g * F.bpg + b;
        }
    }
    return 0;
}

/* Free len blocks starting at blk (all in one group). */
void bfree(uint32_t blk, uint32_t len)
{
    uint8_t buf[BS];
    uint32_t g = blk / F.bpg;
    uint8_t *d = gd(g);

    load_bitmap(g, 0, buf);
    for (uint32_t i = 0; i < len; i++) {
        uint32_t b = blk + i - g * F.bpg;
        buf[b / 8] &= (uint8_t)~(1u << (b % 8));
    }
    store_bitmap(g, 0, buf);
    w16(d, 12, r16(d, 12) + len);
    w32(F.sb, 12, r32(F.sb, 12) + len);
}

/* Allocate an inode number; returns 0 if there is none left. */
uint32_t ialloc(int is_dir)
{
    uint8_t buf[BS];

    for (uint32_t g = 0; g < F.groups; g++) {
        uint8_t *d = gd(g);

        if (r16(d, 14) == 0)
            continue;
        load_bitmap(g, 1, buf);
        for (uint32_t i = 0; i < F.ipg; i++) {
            if (buf[i / 8] & (1u << (i % 8)))
                continue;
            set_bit(buf, i);
            store_bitmap(g, 1, buf);
            w16(d, 14, r16(d, 14) - 1);
            w32(F.sb, 16, r32(F.sb, 16) - 1);
            if (is_dir)
                w16(d, 16, r16(d, 16) + 1);
            /* Inodes past the "unused" mark are not checked by e2fsck: move the mark. */
            if (i >= F.ipg - r16(d, 28))
                w16(d, 28, F.ipg - i - 1);
            return g * F.ipg + i + 1;
        }
    }
    return 0;
}

/* Free inode ino. */
void ifree(uint32_t ino, int is_dir)
{
    uint8_t buf[BS];
    uint32_t g = (ino - 1) / F.ipg;
    uint32_t i = (ino - 1) % F.ipg;
    uint8_t *d = gd(g);

    load_bitmap(g, 1, buf);
    buf[i / 8] &= (uint8_t)~(1u << (i % 8));
    store_bitmap(g, 1, buf);
    w16(d, 14, r16(d, 14) + 1);
    w32(F.sb, 16, r32(F.sb, 16) + 1);
    if (is_dir)
        w16(d, 16, r16(d, 16) - 1);
}

uint64_t isize(const uint8_t *in)
{
    return r32(in, 4) | (uint64_t)r32(in, 108) << 32;
}

void set_isize(uint8_t *in, uint64_t size)
{
    w32(in, 4, (uint32_t)size);
    w32(in, 108, (uint32_t)(size >> 32));
}

/* Physical block of logical block lblk, from the (up to 4) extents in the inode; 0 = hole. */
uint32_t bmap(const uint8_t *in, uint32_t lblk)
{
    const uint8_t *h = in + 40;

    for (int i = 0; i < r16(h, 2); i++) {
        const uint8_t *e = h + 12 + 12 * i;
        uint32_t start = r32(e, 0);
        if (lblk >= start && lblk < start + r16(e, 4))
            return r32(e, 8) + (lblk - start);
    }
    return 0;
}

/* Map lblk to pblk: grow an adjacent extent, or insert a new one in order. */
int ext_add(uint8_t *in, uint32_t lblk, uint32_t pblk)
{
    uint8_t *h = in + 40;
    int n = r16(h, 2);
    int i;

    for (i = 0; i < n; i++) {
        uint8_t *e = h + 12 + 12 * i;
        uint32_t len = r16(e, 4);
        if (r32(e, 0) + len == lblk && r32(e, 8) + len == pblk && len < 32768) {
            w16(e, 4, len + 1);
            w32(in, 28, r32(in, 28) + BS / 512);
            return 0;
        }
    }
    if (n == 4)
        return -EFBIG;
    for (i = n; i > 0 && r32(h + 12 * i, 0) > lblk; i--)
        memcpy(h + 12 + 12 * i, h + 12 * i, 12);
    w32(h + 12 + 12 * i, 0, lblk);
    w16(h + 12 + 12 * i, 4, 1);
    w16(h + 12 + 12 * i, 6, 0);
    w32(h + 12 + 12 * i, 8, pblk);
    w16(h, 2, n + 1);
    w32(in, 28, r32(in, 28) + BS / 512);
    return 0;
}

/* Free every block at or after logical block nblocks. */
void ext_truncate(uint8_t *in, uint32_t nblocks)
{
    uint8_t *h = in + 40;
    int n = r16(h, 2);
    int keep = 0;

    for (int i = 0; i < n; i++) {
        uint8_t *e = h + 12 + 12 * i;
        uint32_t start = r32(e, 0), len = r16(e, 4), cut = 0;

        if (start >= nblocks)
            cut = len;
        else if (start + len > nblocks)
            cut = start + len - nblocks;
        if (cut) {
            bfree(r32(e, 8) + len - cut, cut);
            w32(in, 28, r32(in, 28) - cut * (BS / 512));
        }
        if (cut < len) {
            w16(e, 4, len - cut);
            memmove(h + 12 + 12 * keep, e, 12);
            keep++;
        }
    }
    w16(h, 2, keep);
}
