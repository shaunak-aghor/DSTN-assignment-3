#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "disk.h"
#include "journal.h"

struct fs F;

// bit by bit CRC32C without final invert (thats what ext4 uses)
uint32_t crc32c(uint32_t crc, const void *buf, size_t len)
{
    const uint8_t *p = buf;

    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0x82F63B78u & (0u - (crc & 1u)));
        }
    }
    return crc;
}

/* read 1 block from image */
int bread(uint32_t blk, void *buf)
{
    if (pread(F.fd, buf, BS, (off_t)blk * BS) != BS) {
        return -EIO;
    }
    return 0;
}

/* write 1 block to image */
int bwrite(uint32_t blk, const void *buf)
{
    if (pwrite(F.fd, buf, BS, (off_t)blk * BS) != BS) {
        return -EIO;
    }
    return 0;
}

// get 32-byte group desriptor for g
uint8_t *gd(uint32_t g)
{
    return F.gdt + g * 32;
}

// superblock checksum over everything before s_checksum
void sb_csum(void)
{
    w32(F.sb, 0x3FC, crc32c(~0u, F.sb, 0x3FC));
}

// group desc checksum is low 16 bits of crc32c(seed, group, gd)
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

// restore primary superblock from group 1 backup
static int restore_sb(void)
{
    uint32_t sizes[3] = {8192, 16384, 32768};

    for (int i = 0; i < 3; i++) {
        if (pread(F.fd, F.sb, 1024, (off_t)sizes[i] * BS) != 1024) {
            continue;
        }
        if (sb_ok(F.sb) && r16(F.sb, 90) == 1) {
            w16(F.sb, 90, 0);
            return 1;
        }
    }
    return 0;
}

// reload superblock and GDT from disk
void reload_meta(void)
{
    if (pread(F.fd, F.sb, 1024, 1024) != 1024) {
        return;
    }
    bread(1, F.gdt);
}

static void write_sb(void)
{
    sb_csum();
    if (pwrite(F.fd, F.sb, 1024, 1024) != 1024) {
        return;
    }
    fsync(F.fd);
}

// open image and load sb + group descriptors (try backup if primary is bad)
int fs_load(const char *path, int writable)
{
    int restored = 0;

    F.fd = open(path, writable ? O_RDWR : O_RDONLY);
    if (F.fd < 0) {
        return -errno;
    }

    if (pread(F.fd, F.sb, 1024, 1024) != 1024) {
        return -EIO;
    }
    if (!sb_ok(F.sb)) {
        fprintf(stderr, "superblock: bad magic number or checksum, looking for a backup\n");
        if (!writable || !restore_sb()) {
            return -EIO;
        }
        restored = 1;
    }

    F.bpg = r32(F.sb, 32);
    F.ipg = r32(F.sb, 40);
    F.groups = (r32(F.sb, 4) + F.bpg - 1) / F.bpg;
    F.seed = crc32c(~0u, F.sb + 104, 16);
    bread(1, F.gdt);

    if (restored) {
        // backups free counts might be stale so recompute from GDT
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

    fprintf(stderr, "superblock: magic 0xEF53 found, checksum ok, %u blocks, %u groups, %u free blocks, %u free inodes\n", r32(F.sb, 4), F.groups, r32(F.sb, 12), r32(F.sb, 16));
    return 0;
}

// mount image: load sb/gdt, run journal recovery, set dirty flag
int fs_open(const char *path)
{
    int rc = fs_load(path, 1);

    if (rc < 0) {
        return rc;
    }

    rc = jnl_open();
    if (rc < 0) {
        return rc;
    }

    w32(F.sb, 96, r32(F.sb, 96) | 0x4);
    write_sb();
    fprintf(stderr, "mount: ready\n");
    return 0;
}

// clear needs recovery flag on clean unmount
void fs_close(void)
{
    w32(F.sb, 96, r32(F.sb, 96) & ~0x4u);
    write_sb();
    close(F.fd);
    fprintf(stderr, "unmount: image closed cleanly\n");
}

/* per-inode csum seed from fs seed, ino and generation */
uint32_t inode_seed(uint32_t ino, const uint8_t *in)
{
    uint32_t gen = r32(in, 100);
    uint32_t crc = crc32c(F.seed, &ino, 4);

    return crc32c(crc, &gen, 4);
}

// find block and byte offset of an inode
static void ipos(uint32_t ino, uint32_t *blk, uint32_t *off)
{
    uint32_t g = (ino - 1) / F.ipg;
    uint32_t i = (ino - 1) % F.ipg;

    *blk = r32(gd(g), 8) + i * ISIZE / BS;
    *off = (i * ISIZE) % BS;
}

// read inode into buf
int iread(uint32_t ino, uint8_t *in)
{
    uint8_t blk[BS];
    uint32_t b, off;

    ipos(ino, &b, &off);
    if (mread(b, blk) < 0) {
        return -EIO;
    }
    memcpy(in, blk + off, ISIZE);
    return 0;
}

// update inode csum and write it back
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

    while (p < g) {
        p *= base;
    }
    return p == g;
}

// sparse_super groups: 0, 1, and powers of 3, 5, 7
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

// load block/inode bitmap, or init it if group has UNINIT flag
void load_bitmap(uint32_t g, int inodes, uint8_t *buf)
{
    uint8_t *d = gd(g);
    uint32_t first = g * F.bpg;
    uint32_t nbits;
    uint16_t uninit_flag;
    uint32_t bm_blk;

    if (inodes) {
        nbits = F.ipg;
        uninit_flag = 1;
        bm_blk = r32(d, 4);
    } else {
        nbits = group_blocks(g);
        uninit_flag = 2;
        bm_blk = r32(d, 0);
    }

    if (!(r16(d, 18) & uninit_flag)) {
        mread(bm_blk, buf);
        return;
    }

    memset(buf, 0, BS);
    if (!inodes) {
        // mark sb backup, gdt, bitmaps and inode table blocks used
        if (has_super(g)) {
            set_bit(buf, 0);
            set_bit(buf, 1);
        }
        set_bit(buf, r32(d, 0) - first);
        set_bit(buf, r32(d, 4) - first);
        for (uint32_t i = 0; i < F.ipg * ISIZE / BS; i++) {
            set_bit(buf, r32(d, 8) - first + i);
        }
    }

    for (uint32_t i = nbits; i < BS * 8; i++) {
        set_bit(buf, i);
    }
}

// write bitmap back, update csum and clear UNINIT
static void store_bitmap(uint32_t g, int inodes, uint8_t *buf)
{
    uint8_t *d = gd(g);
    uint32_t len;
    uint32_t bm_blk;
    int csum_off;
    uint16_t uninit_flag;

    if (inodes) {
        len = F.ipg / 8;
        bm_blk = r32(d, 4);
        csum_off = 26;
        uninit_flag = 1;
    } else {
        len = F.bpg / 8;
        bm_blk = r32(d, 0);
        csum_off = 24;
        uninit_flag = 2;
    }

    mwrite(bm_blk, buf);
    w16(d, csum_off, crc32c(F.seed, buf, len) & 0xFFFF);
    w16(d, 18, r16(d, 18) & ~uninit_flag);
}

// allcoate a free block starting near goal, 0 if full
uint32_t balloc(uint32_t goal)
{
    uint8_t buf[BS];
    uint32_t g0 = goal / F.bpg;

    if (g0 >= F.groups) {
        g0 = 0;
    }

    for (uint32_t k = 0; k < F.groups; k++) {
        uint32_t g = (g0 + k) % F.groups;
        uint32_t n = group_blocks(g);
        uint32_t start = 0;
        uint8_t *d = gd(g);

        if (k == 0) {
            start = goal % F.bpg;
        }
        if (r16(d, 12) == 0) {
            continue;
        }

        load_bitmap(g, 0, buf);
        for (uint32_t i = 0; i < n; i++) {
            uint32_t b = (start + i) % n;
            if (buf[b / 8] & (1u << (b % 8))) {
                continue;
            }

            set_bit(buf, b);
            store_bitmap(g, 0, buf);
            w16(d, 12, r16(d, 12) - 1);
            w32(F.sb, 12, r32(F.sb, 12) - 1);
            return g * F.bpg + b;
        }
    }
    return 0;
}

// free len contiguous blocks (assumed in same group)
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

// pick a free inode, returns 0 when none left
uint32_t ialloc(int is_dir)
{
    uint8_t buf[BS];

    for (uint32_t g = 0; g < F.groups; g++) {
        uint8_t *d = gd(g);

        if (r16(d, 14) == 0) {
            continue;
        }
        load_bitmap(g, 1, buf);
        for (uint32_t i = 0; i < F.ipg; i++) {
            if (buf[i / 8] & (1u << (i % 8))) {
                continue;
            }
            set_bit(buf, i);
            store_bitmap(g, 1, buf);
            w16(d, 14, r16(d, 14) - 1);
            w32(F.sb, 16, r32(F.sb, 16) - 1);
            if (is_dir) {
                w16(d, 16, r16(d, 16) + 1);
            }
            // bump unused inodes count
            if (i >= F.ipg - r16(d, 28)) {
                w16(d, 28, F.ipg - i - 1);
            }
            return g * F.ipg + i + 1;
        }
    }
    return 0;
}

/* free an inode */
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
    if (is_dir) {
        w16(d, 16, r16(d, 16) - 1);
    }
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

#define EXT_MAGIC 0xF30A
#define EXT_BLK_MAX ((BS - 12 - 4) / 12)

static uint32_t leaf_bmap(const uint8_t *h, uint32_t lblk)
{
    for (int i = 0; i < r16(h, 2); i++) {
        const uint8_t *e = h + 12 + 12 * i;
        uint32_t start = r32(e, 0);
        if (lblk >= start && lblk < start + r16(e, 4)) {
            return r32(e, 8) + (lblk - start);
        }
    }
    return 0;
}

static int find_idx(const uint8_t *h, uint32_t lblk)
{
    int n = r16(h, 2);
    int k = 0;

    for (int i = 0; i < n; i++) {
        if (r32(h + 12 + 12 * i, 0) <= lblk) {
            k = i;
        }
    }
    return k;
}

static void ext_write_leaf(uint32_t ino, const uint8_t *in, uint32_t blk, uint8_t *buf)
{
    uint32_t max = r16(buf, 4);
    uint32_t tail = 12 + max * 12;

    w32(buf, tail, crc32c(inode_seed(ino, in), buf, tail));
    mwrite(blk, buf);
}

// lookup physical block for lblk from depth 0 or 1 extents (0 means hole)
uint32_t bmap(const uint8_t *in, uint32_t lblk)
{
    const uint8_t *h = in + 40;
    uint8_t buf[BS];
    int k;

    if (r16(h, 6) == 0) {
        return leaf_bmap(h, lblk);
    }
    if (r16(h, 6) != 1 || r16(h, 2) == 0 || lblk < r32(h + 12, 0)) {
        return 0;
    }

    k = find_idx(h, lblk);
    if (mread(r32(h + 12 + 12 * k, 4), buf) < 0) {
        return 0;
    }
    return leaf_bmap(buf, lblk);
}

static int leaf_insert(uint8_t *h, uint32_t lblk, uint32_t pblk)
{
    int n = r16(h, 2);
    int max = r16(h, 4);
    int i;

    for (i = 0; i < n; i++) {
        uint8_t *e = h + 12 + 12 * i;
        uint32_t len = r16(e, 4);
        if (r32(e, 0) + len == lblk && r32(e, 8) + len == pblk && len < 32768) {
            w16(e, 4, len + 1);
            return 0;
        }
    }
    if (n >= max) {
        return -ENOSPC;
    }
    for (i = n; i > 0 && r32(h + 12 * i, 0) > lblk; i--) {
        memcpy(h + 12 + 12 * i, h + 12 * i, 12);
    }
    w32(h + 12 + 12 * i, 0, lblk);
    w16(h + 12 + 12 * i, 4, 1);
    w16(h + 12 + 12 * i, 6, 0);
    w32(h + 12 + 12 * i, 8, pblk);
    w16(h, 2, n + 1);
    return 0;
}

static void insert_idx(uint8_t *h, uint32_t lblk, uint32_t leaf_blk)
{
    int n = r16(h, 2);
    int i;

    for (i = n; i > 0 && r32(h + 12 * i, 0) > lblk; i--) {
        memcpy(h + 12 + 12 * i, h + 12 * i, 12);
    }
    w32(h + 12 + 12 * i, 0, lblk);
    w32(h + 12 + 12 * i, 4, leaf_blk);
    w16(h + 12 + 12 * i, 8, 0);
    w16(h + 12 + 12 * i, 10, 0);
    w16(h, 2, n + 1);
}

static int grow_ext_tree(uint32_t ino, uint8_t *in, uint32_t goal)
{
    uint8_t *h = in + 40;
    uint8_t leaf[BS];
    int n = r16(h, 2);
    uint32_t first = r32(h + 12, 0);
    uint32_t leaf_blk = balloc(goal);

    if (!leaf_blk) {
        return -ENOSPC;
    }

    memset(leaf, 0, BS);
    w16(leaf, 0, EXT_MAGIC);
    w16(leaf, 2, n);
    w16(leaf, 4, EXT_BLK_MAX);
    w16(leaf, 6, 0);
    memcpy(leaf + 12, h + 12, (size_t)n * 12);
    ext_write_leaf(ino, in, leaf_blk, leaf);

    memset(h + 12, 0, 48);
    w16(h, 2, 0);
    w16(h, 6, 1);
    insert_idx(h, first, leaf_blk);
    w32(in, 28, r32(in, 28) + BS / 512);
    return 0;
}

static int split_ext_leaf(uint32_t ino, uint8_t *in, uint32_t leaf_blk, uint8_t *leaf)
{
    uint8_t *h = in + 40;
    uint8_t upper[BS];
    int total = r16(leaf, 2);
    int half = total / 2;
    int ucnt = total - half;
    uint32_t ublk;

    if (r16(h, 2) >= 4) {
        return -EFBIG;
    }

    ublk = balloc(leaf_blk + 1);
    if (!ublk) {
        return -ENOSPC;
    }

    memset(upper, 0, BS);
    w16(upper, 0, EXT_MAGIC);
    w16(upper, 2, ucnt);
    w16(upper, 4, EXT_BLK_MAX);
    w16(upper, 6, 0);
    memcpy(upper + 12, leaf + 12 + 12 * half, (size_t)ucnt * 12);
    w16(leaf, 2, half);

    ext_write_leaf(ino, in, ublk, upper);
    ext_write_leaf(ino, in, leaf_blk, leaf);

    insert_idx(h, r32(upper + 12, 0), ublk);
    w32(in, 28, r32(in, 28) + BS / 512);
    return 0;
}

// map lblk -> pblk by extending an existing extent or inserting new one (grows to depth 1 if needed)
int ext_add(uint32_t ino, uint8_t *in, uint32_t lblk, uint32_t pblk)
{
    uint8_t *h = in + 40;
    uint8_t leaf[BS];
    int k, rc;
    uint32_t leaf_blk;

    if (r16(h, 6) == 0) {
        rc = leaf_insert(h, lblk, pblk);
        if (rc == 0) {
            w32(in, 28, r32(in, 28) + BS / 512);
            return 0;
        }
        rc = grow_ext_tree(ino, in, pblk);
        if (rc < 0) {
            return rc;
        }
    }
    if (r16(h, 6) != 1) {
        return -EFBIG;
    }

    k = find_idx(h, lblk);
    leaf_blk = r32(h + 12 + 12 * k, 4);
    if (mread(leaf_blk, leaf) < 0) {
        return -EIO;
    }

    rc = leaf_insert(leaf, lblk, pblk);
    if (rc == -ENOSPC) {
        rc = split_ext_leaf(ino, in, leaf_blk, leaf);
        if (rc < 0) {
            return rc;
        }
        return ext_add(ino, in, lblk, pblk);
    }

    if (lblk < r32(h + 12 + 12 * k, 0)) {
        w32(h + 12 + 12 * k, 0, lblk);
    }
    ext_write_leaf(ino, in, leaf_blk, leaf);
    w32(in, 28, r32(in, 28) + BS / 512);
    return 0;
}

static void leaf_truncate(uint8_t *in, uint8_t *h, uint32_t nblocks)
{
    int n = r16(h, 2);
    int keep = 0;

    for (int i = 0; i < n; i++) {
        uint8_t *e = h + 12 + 12 * i;
        uint32_t start = r32(e, 0);
        uint32_t len = r16(e, 4);
        uint32_t cut = 0;

        if (start >= nblocks) {
            cut = len;
        } else if (start + len > nblocks) {
            cut = start + len - nblocks;
        }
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

// truncate extents and free blocks past nblocks
void ext_truncate(uint32_t ino, uint8_t *in, uint32_t nblocks)
{
    uint8_t *h = in + 40;
    uint8_t leaf[BS];
    int n, keep = 0;

    if (r16(h, 6) == 0) {
        leaf_truncate(in, h, nblocks);
        return;
    }
    if (r16(h, 6) != 1) {
        return;
    }

    n = r16(h, 2);
    for (int i = 0; i < n; i++) {
        uint8_t *idx = h + 12 + 12 * i;
        uint32_t leaf_blk = r32(idx, 4);

        mread(leaf_blk, leaf);
        leaf_truncate(in, leaf, nblocks);
        if (r16(leaf, 2) == 0) {
            bfree(leaf_blk, 1);
            w32(in, 28, r32(in, 28) - BS / 512);
        } else {
            ext_write_leaf(ino, in, leaf_blk, leaf);
            memmove(h + 12 + 12 * keep, idx, 12);
            keep++;
        }
    }

    w16(h, 2, keep);
    if (keep == 0) {
        memset(h + 12, 0, 48);
        w16(h, 6, 0);
    } else if (keep == 1) {
        uint32_t leaf_blk = r32(h + 12, 4);
        mread(leaf_blk, leaf);
        if (r16(leaf, 2) <= 4) {
            int cnt = r16(leaf, 2);
            memset(h + 12, 0, 48);
            memcpy(h + 12, leaf + 12, (size_t)cnt * 12);
            w16(h, 2, cnt);
            w16(h, 6, 0);
            bfree(leaf_blk, 1);
            w32(in, 28, r32(in, 28) - BS / 512);
        }
    }
}
