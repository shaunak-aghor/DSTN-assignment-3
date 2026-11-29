/*
 * ext4inspect: print our own view of on-disk structures, to compare with
 * dumpe2fs and debugfs while debugging (docs/fuse-book, chapter 6).
 *
 *   ext4inspect IMAGE sb
 *   ext4inspect IMAGE group N
 *   ext4inspect IMAGE inode N
 *   ext4inspect IMAGE extents N
 *   ext4inspect IMAGE dir N
 *   ext4inspect IMAGE block N
 *
 * The image is opened read-only. Field names follow dumpe2fs and debugfs where
 * they exist, so the outputs can be compared line by line.
 */
#include "blockdev.h"
#include "byteorder.h"
#include "csum.h"
#include "ext4_disk.h"
#include "extent.h"
#include "fs.h"
#include "inode.h"
#include "log.h"
#include "super.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "usage: %s IMAGE sb\n"
            "       %s IMAGE group N | inode N | extents N | dir N | block N\n",
            prog, prog);
}

/* Parse a decimal number; returns 0 on success, -1 if s is not a number. */
static int parse_u32(const char *s, uint32_t *out)
{
    char *end = NULL;
    unsigned long value = 0;

    value = strtoul(s, &end, 10);
    if (end == s || *end != '\0' || value > UINT32_MAX) {
        return -1;
    }
    *out = (uint32_t)value;
    return 0;
}

static void print_uuid(const uint8_t *uuid)
{
    int i = 0;

    for (i = 0; i < 16; i++) {
        printf("%02x", uuid[i]);
        if (i == 3 || i == 5 || i == 7 || i == 9) {
            printf("-");
        }
    }
    printf("\n");
}

static int cmd_sb(struct fs *fs)
{
    const struct ext4_super_block *sb = &fs->sb;

    printf("Filesystem UUID:          ");
    print_uuid(sb->s_uuid);
    printf("Filesystem magic number:  0x%04X\n", le16(sb->s_magic));
    printf("Feature compat:           0x%08x\n", le32(sb->s_feature_compat));
    printf("Feature incompat:         0x%08x\n", le32(sb->s_feature_incompat));
    printf("Feature ro_compat:        0x%08x\n", le32(sb->s_feature_ro_compat));
    printf("Inode count:              %u\n", le32(sb->s_inodes_count));
    printf("Block count:              %llu\n", (unsigned long long)sb_blocks_count(sb));
    printf("Reserved block count:     %llu\n", (unsigned long long)sb_r_blocks_count(sb));
    printf("Free blocks:              %llu\n", (unsigned long long)sb_free_blocks_count(sb));
    printf("Free inodes:              %u\n", le32(sb->s_free_inodes_count));
    printf("First block:              %u\n", le32(sb->s_first_data_block));
    printf("Block size:               %u\n", fs->block_size);
    printf("Blocks per group:         %u\n", le32(sb->s_blocks_per_group));
    printf("Inodes per group:         %u\n", le32(sb->s_inodes_per_group));
    printf("First inode:              %u\n", le32(sb->s_first_ino));
    printf("Inode size:               %u\n", fs->inode_size);
    printf("Groups:                   %u\n", fs->n_groups);
    printf("Checksum:                 0x%08x\n", le32(sb->s_checksum));
    return 0;
}

static int cmd_group(struct fs *fs, uint32_t g)
{
    const struct ext4_group_desc *gd = gd_get(fs, g);
    uint32_t first = 0;
    uint32_t last = 0;
    uint32_t itable = 0;
    uint32_t itable_blocks = 0;

    if (gd == NULL) {
        fprintf(stderr, "group %u does not exist (%u groups)\n", g, fs->n_groups);
        return -1;
    }

    first = group_first_block(fs, g);
    last = first + le32(fs->sb.s_blocks_per_group) - 1u;
    if ((uint64_t)last >= sb_blocks_count(&fs->sb)) {
        last = (uint32_t)(sb_blocks_count(&fs->sb) - 1u);
    }
    itable = gd_inode_table(fs, g);
    itable_blocks = le32(fs->sb.s_inodes_per_group) * fs->inode_size / fs->block_size;

    printf("Group %u: (Blocks %u-%u) csum 0x%04x flags 0x%04x%s\n", g, first, last,
           le16(gd->bg_checksum), le16(gd->bg_flags), group_has_super(g) ? " [has super]" : "");
    printf("  Block bitmap at %u, csum 0x%04x\n", gd_block_bitmap(fs, g),
           le16(gd->bg_block_bitmap_csum_lo));
    printf("  Inode bitmap at %u, csum 0x%04x\n", gd_inode_bitmap(fs, g),
           le16(gd->bg_inode_bitmap_csum_lo));
    printf("  Inode table at %u-%u\n", itable, itable + itable_blocks - 1u);
    printf("  %u free blocks, %u free inodes, %u directories, %u unused inodes\n",
           le16(gd->bg_free_blocks_count_lo), le16(gd->bg_free_inodes_count_lo),
           le16(gd->bg_used_dirs_count_lo), le16(gd->bg_itable_unused_lo));
    return 0;
}

static const char *type_name(const struct ext4_inode *inode)
{
    uint16_t mode = le16(inode->i_mode);
    uint16_t type = mode & 0xF000u;

    if (type == 0x8000u) {
        return "regular";
    }
    if (type == 0x4000u) {
        return "directory";
    }
    if (type == 0xA000u) {
        return "symlink";
    }
    return "other";
}

static int cmd_inode(struct fs *fs, uint32_t ino)
{
    struct ext4_inode inode;
    uint32_t uid = 0;
    uint32_t gid = 0;
    int rc = 0;

    rc = inode_read(fs, ino, &inode);
    if (rc < 0) {
        fprintf(stderr, "inode %u: error %d\n", ino, rc);
        return -1;
    }

    printf("Inode: %u   Type: %s    Mode:  %04o   Flags: 0x%x\n", ino, type_name(&inode),
           le16(inode.i_mode) & 07777u, le32(inode.i_flags));
    printf("Generation: %u\n", le32(inode.i_generation));
    uid = (uint32_t)le16(inode.i_uid) | ((uint32_t)le16(inode.l_i_uid_high) << 16);
    gid = (uint32_t)le16(inode.i_gid) | ((uint32_t)le16(inode.l_i_gid_high) << 16);
    printf("User: %u   Group: %u   Size: %llu\n", uid, gid,
           (unsigned long long)inode_size(&inode));
    printf("Links: %u   Blockcount: %u\n", le16(inode.i_links_count), le32(inode.i_blocks_lo));
    printf("ctime: %u  atime: %u  mtime: %u  dtime: %u\n", le32(inode.i_ctime),
           le32(inode.i_atime), le32(inode.i_mtime), le32(inode.i_dtime));
    printf("Size of extra inode fields: %u\n", le16(inode.i_extra_isize));
    printf("Inode checksum: 0x%04x%04x\n", le16(inode.i_checksum_hi), le16(inode.i_checksum_lo));
    return 0;
}

/*
 * Print one node of an extent tree: its header, then its index or leaf entries.
 * capacity is the number of entries that fit in the node's buffer (4 or 340);
 * max_depth is 1 for the root and 0 for a block below it (our trees, 1.3).
 * Returns 0, or -1 if the header is not a valid extent header for that buffer.
 */
static int print_extent_node(const uint8_t *node, uint32_t capacity, uint16_t max_depth,
                             const char *where)
{
    const struct ext4_extent_header *eh = (const struct ext4_extent_header *)node;
    uint16_t entries = le16(eh->eh_entries);
    uint16_t depth = le16(eh->eh_depth);
    uint16_t i = 0;

    printf("%s: magic 0x%04x entries %u max %u depth %u\n", where, le16(eh->eh_magic),
           entries, le16(eh->eh_max), depth);
    /* Same rules as the tree walker: entries <= eh_max <= what fits in the buffer. */
    if (le16(eh->eh_magic) != EXT4_EXTENT_MAGIC || le16(eh->eh_max) > capacity ||
        entries > le16(eh->eh_max) || depth > max_depth) {
        fprintf(stderr, "%s: corrupt extent header\n", where);
        return -1;
    }

    for (i = 0; i < entries; i++) {
        const uint8_t *entry = node + 12u + 12u * i;

        if (depth > 0u) {
            uint32_t first_lblk = le32_at(entry);
            uint32_t leaf = le32_at(entry + 4);

            printf("  index %u: logical %u -> block %u\n", i, first_lblk, leaf);
        } else {
            uint32_t first_lblk = le32_at(entry);
            uint16_t len = le16_at(entry + 4);
            uint32_t start = le32_at(entry + 8);
            bool unwritten = len > 32768u;

            if (unwritten) {
                len = (uint16_t)(len - 32768u);
            }
            printf("  extent %u: logical %u-%u -> physical %u-%u (%u blocks)%s\n", i,
                   first_lblk, first_lblk + len - 1u, start, start + len - 1u, len,
                   unwritten ? " unwritten" : "");
        }
    }
    return 0;
}

static int cmd_extents(struct fs *fs, uint32_t ino)
{
    struct ext4_inode inode;
    const uint8_t *root = NULL;
    uint8_t block[BDEV_BLOCK_SIZE];
    uint16_t entries = 0;
    uint16_t i = 0;
    uint32_t seed = 0;
    char where[64];
    int rc = 0;

    rc = inode_read(fs, ino, &inode);
    if (rc < 0) {
        fprintf(stderr, "inode %u: error %d\n", ino, rc);
        return -1;
    }
    if (!inode_uses_extents(&inode)) {
        fprintf(stderr, "inode %u does not use extents\n", ino);
        return -1;
    }

    root = (const uint8_t *)inode.i_block;
    if (print_extent_node(root, 4u, 1u, "root (in inode)") < 0) {
        return -1;
    }

    /* Our trees have depth at most 1 (1.3), so one level of children is enough. */
    if (le16_at(root + 6) == 0u) {
        return 0;
    }
    if (fs->has_csum) {
        seed = csum_inode_seed(fs->fs_seed, ino, le32(inode.i_generation));
    }
    entries = le16_at(root + 2);
    for (i = 0; i < entries; i++) {
        uint32_t leaf = le32_at(root + 12u + 12u * i + 4u);

        rc = bdev_read(&fs->dev, leaf, block);
        if (rc < 0) {
            fprintf(stderr, "read block %u: error %d\n", leaf, rc);
            return -1;
        }
        if (fs->has_csum && !csum_extblk_verify(seed, block, fs->block_size)) {
            fprintf(stderr, "block %u: extent block checksum mismatch\n", leaf);
            return -1;
        }
        snprintf(where, sizeof(where), "block %u", leaf);
        if (print_extent_node(block, 340u, 0u, where) < 0) {
            return -1;
        }
    }
    return 0;
}

/*
 * Print every entry of one directory block, including empty ones and the tail.
 * Returns 0, or -1 for a record that does not fit in the block.
 */
static int print_dir_block(const uint8_t *block, uint32_t block_size, uint32_t pblk)
{
    uint32_t off = 0;

    printf("block %u:\n", pblk);
    while (off + 8u <= block_size) {
        uint32_t ino = le32_at(block + off);
        uint16_t rec_len = le16_at(block + off + 4u);
        uint8_t name_len = block[off + 6u];
        uint8_t type = block[off + 7u];

        /* The record (a multiple of 4 bytes) and its name must lie inside the block. */
        if (rec_len < 8u || (rec_len % 4u) != 0u || off + rec_len > block_size ||
            8u + name_len > rec_len) {
            printf("  off %4u: corrupt record (rec_len %u, name_len %u)\n", off, rec_len,
                   name_len);
            return -1;
        }
        printf("  off %4u: inode %-6u rec_len %-5u name_len %-3u type 0x%02x  %.*s\n", off,
               ino, rec_len, name_len, type, (int)name_len, (const char *)block + off + 8u);
        off += rec_len;
    }

    /* The rec_len values add up to exactly the block size (1.4). */
    if (off != block_size) {
        printf("  records end at %u, not at the block end %u\n", off, block_size);
        return -1;
    }
    return 0;
}

static int cmd_dir(struct fs *fs, uint32_t ino)
{
    struct ext4_inode inode;
    uint8_t block[BDEV_BLOCK_SIZE];
    uint64_t size = 0;
    uint32_t nblocks = 0;
    uint32_t lblk = 0;
    uint32_t seed = 0;
    int rc = 0;

    rc = inode_read(fs, ino, &inode);
    if (rc < 0) {
        fprintf(stderr, "inode %u: error %d\n", ino, rc);
        return -1;
    }
    if (!inode_is_dir(&inode)) {
        fprintf(stderr, "inode %u is not a directory\n", ino);
        return -1;
    }

    if (fs->has_csum) {
        seed = csum_inode_seed(fs->fs_seed, ino, le32(inode.i_generation));
    }
    size = inode_size(&inode);
    nblocks = (uint32_t)(size / fs->block_size);
    for (lblk = 0; lblk < nblocks; lblk++) {
        uint64_t pblk = 0;
        uint32_t len = 0;

        rc = ext_map(fs, ino, &inode, lblk, &pblk, &len);
        if (rc < 0 || pblk == 0u) {
            fprintf(stderr, "logical block %u: not mapped (%d)\n", lblk, rc);
            return -1;
        }
        rc = bdev_read(&fs->dev, pblk, block);
        if (rc < 0) {
            fprintf(stderr, "read block %llu: error %d\n", (unsigned long long)pblk, rc);
            return -1;
        }
        if (fs->has_csum && !csum_dirblk_verify(seed, block, fs->block_size)) {
            fprintf(stderr, "block %llu: directory block checksum mismatch\n",
                    (unsigned long long)pblk);
            return -1;
        }
        if (print_dir_block(block, fs->block_size, (uint32_t)pblk) < 0) {
            return -1;
        }
    }
    return 0;
}

/* Hex dump in the style of hexdump -C; repeated lines are shown as "*". */
static int cmd_block(struct fs *fs, uint32_t blk)
{
    uint8_t block[BDEV_BLOCK_SIZE];
    uint32_t off = 0;
    bool skipping = false;
    int rc = 0;

    rc = bdev_read(&fs->dev, blk, block);
    if (rc < 0) {
        fprintf(stderr, "read block %u: error %d\n", blk, rc);
        return -1;
    }

    for (off = 0; off < fs->block_size; off += 16u) {
        uint32_t i = 0;

        if (off > 0u && memcmp(block + off, block + off - 16u, 16u) == 0) {
            if (!skipping) {
                printf("*\n");
                skipping = true;
            }
            continue;
        }
        skipping = false;

        printf("%04x  ", off);
        for (i = 0; i < 16u; i++) {
            printf("%02x ", block[off + i]);
        }
        printf(" |");
        for (i = 0; i < 16u; i++) {
            uint8_t c = block[off + i];

            if (c >= 0x20u && c < 0x7Fu) {
                printf("%c", c);
            } else {
                printf(".");
            }
        }
        printf("|\n");
    }
    return 0;
}

int main(int argc, char *argv[])
{
    struct fs fs;
    const char *cmd = NULL;
    uint32_t number = 0;
    int rc = 0;

    log_init();

    if (argc < 3) {
        print_usage(argv[0]);
        return 2;
    }
    cmd = argv[2];
    if (strcmp(cmd, "sb") == 0) {
        if (argc != 3) {
            print_usage(argv[0]);
            return 2;
        }
    } else {
        if (argc != 4 || parse_u32(argv[3], &number) != 0) {
            print_usage(argv[0]);
            return 2;
        }
    }

    rc = fs_mount(&fs, argv[1], true);
    if (rc < 0) {
        fprintf(stderr, "%s: cannot open '%s': %s\n", argv[0], argv[1], strerror(-rc));
        return 1;
    }

    if (strcmp(cmd, "sb") == 0) {
        rc = cmd_sb(&fs);
    } else if (strcmp(cmd, "group") == 0) {
        rc = cmd_group(&fs, number);
    } else if (strcmp(cmd, "inode") == 0) {
        rc = cmd_inode(&fs, number);
    } else if (strcmp(cmd, "extents") == 0) {
        rc = cmd_extents(&fs, number);
    } else if (strcmp(cmd, "dir") == 0) {
        rc = cmd_dir(&fs, number);
    } else if (strcmp(cmd, "block") == 0) {
        rc = cmd_block(&fs, number);
    } else {
        print_usage(argv[0]);
        rc = -2;
    }

    fs_unmount(&fs);
    if (rc == -2) {
        return 2;
    }
    if (rc < 0) {
        return 1;
    }
    return 0;
}
