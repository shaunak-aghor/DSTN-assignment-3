/*
 * Changing directories: add and remove entries, create the first block of a new
 * directory, and test for emptiness (presentation 1.4).
 *
 * A directory block is a list of ext4_dir_entry_2 records; the rec_len values add
 * up to the usable size of the block. With metadata_csum the last 12 bytes are a
 * checksum tail, so the usable size is B - 12.
 */
#include "dir.h"
#include "alloc.h"
#include "bcache.h"
#include "blockdev.h"
#include "byteorder.h"
#include "csum.h"
#include "ext4_disk.h"
#include "extent.h"
#include "fs.h"
#include "inode.h"
#include "log.h"
#include "super.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DIRENT_HEADER_SIZE 8u

/* Space needed by an entry with a name of n bytes: header + name, rounded up to 4. */
static uint32_t needed(uint32_t name_len)
{
    uint32_t size = DIRENT_HEADER_SIZE + name_len + 3u;

    return size & ~3u;
}

/* Bytes of a block that hold entries (the checksum tail is not part of them). */
static uint32_t usable_size(const struct fs *fs)
{
    if (fs->has_csum) {
        return fs->block_size - (uint32_t)sizeof(struct ext4_dir_entry_tail);
    }
    return fs->block_size;
}

static uint32_t dir_seed(const struct fs *fs, uint32_t dir_ino, const struct ext4_inode *dir)
{
    if (!fs->has_csum) {
        return 0;
    }
    return csum_inode_seed(fs->fs_seed, dir_ino, le32(dir->i_generation));
}

/* Write one entry header and name at offset off of buf. */
static void put_entry(uint8_t *buf, uint32_t off, uint32_t ino, uint32_t rec_len,
                      const char *name, uint8_t file_type)
{
    size_t name_len = strlen(name);

    set_le32(buf + off, ino);
    set_le16(buf + off + 4u, (uint16_t)rec_len);
    buf[off + 6u] = (uint8_t)name_len;
    buf[off + 7u] = file_type;
    memcpy(buf + off + DIRENT_HEADER_SIZE, name, name_len);
}

static int read_dir_block(struct fs *fs, uint32_t seed, uint64_t blk, uint8_t *buf)
{
    int rc = bc_read(fs, blk, buf);

    if (rc < 0) {
        return rc;
    }
    if (fs->has_csum && !csum_dirblk_verify(seed, buf, fs->block_size)) {
        LOG_ERR("dir: checksum mismatch in block %llu", (unsigned long long)blk);
        return -EIO;
    }
    return 0;
}

static int write_dir_block(struct fs *fs, uint32_t seed, uint64_t blk, uint8_t *buf)
{
    if (fs->has_csum) {
        int rc = csum_dirblk_set(seed, buf, fs->block_size);

        if (rc < 0) {
            return rc;
        }
    }
    return bc_write(fs, blk, buf);
}

/* rec_len must be at least 8, a multiple of 4, and stay inside the block. */
static bool rec_len_ok(uint32_t off, uint32_t rec_len, uint32_t name_len, uint32_t limit)
{
    if (rec_len < DIRENT_HEADER_SIZE || (rec_len % 4u) != 0u) {
        return false;
    }
    if (off + rec_len > limit) {
        return false;
    }
    return DIRENT_HEADER_SIZE + name_len <= rec_len;
}

static void touch_dir(struct ext4_inode *dir)
{
    uint32_t now = (uint32_t)time(NULL);

    set_le32(&dir->i_mtime, now);
    set_le32(&dir->i_ctime, now);
}

uint8_t dir_file_type(uint16_t mode)
{
    uint16_t type = mode & 0xF000u;

    if (type == 0x8000u) {
        return EXT4_FT_REG_FILE;
    }
    if (type == 0x4000u) {
        return EXT4_FT_DIR;
    }
    if (type == 0xA000u) {
        return EXT4_FT_SYMLINK;
    }
    if (type == 0x2000u) {
        return EXT4_FT_CHRDEV;
    }
    if (type == 0x6000u) {
        return EXT4_FT_BLKDEV;
    }
    if (type == 0x1000u) {
        return EXT4_FT_FIFO;
    }
    if (type == 0xC000u) {
        return EXT4_FT_SOCK;
    }
    return EXT4_FT_UNKNOWN;
}

/*
 * Steps 1 and 2 of the insert in one block: find an unused entry that is big enough,
 * or an entry with enough slack, and put the new entry there.
 * Returns 1 if the entry was placed, 0 if the block has no room, or -EIO.
 */
static int add_in_block(uint8_t *buf, uint32_t limit, const char *name, uint32_t ino,
                        uint8_t file_type)
{
    uint32_t need = needed((uint32_t)strlen(name));
    uint32_t off = 0;

    /* A whole 8-byte header must remain before it is read. */
    while (off + DIRENT_HEADER_SIZE <= limit) {
        uint32_t e_ino = le32_at(buf + off);
        uint32_t rec_len = le16_at(buf + off + 4u);
        uint32_t name_len = buf[off + 6u];
        uint32_t used = needed(name_len);

        if (!rec_len_ok(off, rec_len, name_len, limit)) {
            LOG_ERR("dir: corrupt rec_len %u at offset %u", rec_len, off);
            return -EIO;
        }

        if (e_ino == 0u && rec_len >= need) {
            /* An unused entry: take it with its whole rec_len. */
            put_entry(buf, off, ino, rec_len, name, file_type);
            return 1;
        }
        if (e_ino != 0u && rec_len - used >= need) {
            /* Shrink e to its needed size; the new entry takes the rest. */
            set_le16(buf + off + 4u, (uint16_t)used);
            put_entry(buf, off + used, ino, rec_len - used, name, file_type);
            return 1;
        }
        off += rec_len;
    }
    /* The rec_len values must add up to exactly the usable size (1.4). */
    if (off != limit) {
        LOG_ERR("dir: records end at %u, not at %u", off, limit);
        return -EIO;
    }
    return 0;
}

/* Step 3: no block has room, so append one block that holds only the new entry. */
static int add_new_block(struct fs *fs, uint32_t dir_ino, struct ext4_inode *dir,
                         uint32_t nblocks, const char *name, uint32_t ino, uint8_t file_type)
{
    uint32_t seed = dir_seed(fs, dir_ino, dir);
    uint64_t goal = 0;
    uint64_t blk = 0;
    uint32_t got = 0;
    uint32_t len = 0;
    uint8_t *buf = NULL;
    int rc = 0;

    /* Place the new block right after the last one if possible. */
    if (nblocks > 0u) {
        rc = ext_map(fs, dir_ino, dir, nblocks - 1u, &goal, &len);
        if (rc < 0) {
            return rc;
        }
        goal = goal + 1u;
    }
    /* Buffer first, then block, then its content, and only then the mapping: every
     * failure before ext_insert can simply give the block back. */
    buf = calloc(1, fs->block_size);
    if (buf == NULL) {
        return -ENOMEM;
    }
    rc = balloc(fs, goal, 1u, &blk, &got);
    if (rc < 0) {
        free(buf);
        return rc;
    }
    put_entry(buf, 0, ino, usable_size(fs), name, file_type);
    rc = write_dir_block(fs, seed, blk, buf);
    free(buf);
    if (rc == 0) {
        rc = ext_insert(fs, dir_ino, dir, nblocks, 1u, blk);
    }
    if (rc < 0) {
        int frc = bfree(fs, blk, 1u);

        if (frc < 0) {
            LOG_ERR("dir: new block %llu stays allocated after an error: %d",
                    (unsigned long long)blk, frc);
        }
        return rc;
    }

    set_le32(&dir->i_size_lo, (nblocks + 1u) * fs->block_size);
    return 0;
}

/* Check a new name: 1..255 bytes, no '/', not "." or "..". */
static int check_name(const char *name)
{
    size_t len = strlen(name);

    if (len == 0u || strchr(name, '/') != NULL) {
        return -EINVAL;
    }
    if (len > DIR_NAME_MAX) {
        return -ENAMETOOLONG;
    }
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return -EEXIST;
    }
    return 0;
}

int dir_add(struct fs *fs, uint32_t dir_ino, const char *name, uint32_t ino,
            uint8_t file_type)
{
    struct ext4_inode dir;
    uint32_t existing = 0;
    uint32_t seed = 0;
    uint32_t nblocks = 0;
    uint32_t lblk = 0;
    uint8_t *buf = NULL;
    int placed = 0;
    int rc = 0;

    rc = check_name(name);
    if (rc < 0) {
        return rc;
    }
    rc = dir_lookup(fs, dir_ino, name, &existing);
    if (rc == 0) {
        return -EEXIST;
    }
    if (rc != -ENOENT) {
        return rc;
    }

    rc = inode_read(fs, dir_ino, &dir);
    if (rc < 0) {
        return rc;
    }
    if (!inode_is_dir(&dir)) {
        return -ENOTDIR;
    }
    seed = dir_seed(fs, dir_ino, &dir);
    nblocks = (uint32_t)(inode_size(&dir) / fs->block_size);

    buf = malloc(fs->block_size);
    if (buf == NULL) {
        return -ENOMEM;
    }

    for (lblk = 0; lblk < nblocks && placed == 0; lblk++) {
        uint64_t pblk = 0;
        uint32_t len = 0;

        rc = ext_map(fs, dir_ino, &dir, lblk, &pblk, &len);
        if (rc == 0 && pblk == 0u) {
            rc = -EIO;
        }
        if (rc == 0) {
            rc = read_dir_block(fs, seed, pblk, buf);
        }
        if (rc == 0) {
            placed = add_in_block(buf, usable_size(fs), name, ino, file_type);
        }
        if (placed < 0) {
            rc = placed;
        }
        if (rc < 0) {
            free(buf);
            return rc;
        }
        if (placed == 1) {
            rc = write_dir_block(fs, seed, pblk, buf);
        }
    }
    free(buf);
    if (rc < 0) {
        return rc;
    }

    if (placed == 0) {
        rc = add_new_block(fs, dir_ino, &dir, nblocks, name, ino, file_type);
        if (rc < 0) {
            return rc;
        }
    }

    touch_dir(&dir);
    return inode_write(fs, dir_ino, &dir);
}

/*
 * Find name in one block and remove it. Returns 1 and the inode number if found,
 * 0 if not in this block, or -EIO.
 */
static int remove_in_block(uint8_t *buf, uint32_t limit, const char *name, uint32_t *ino)
{
    size_t name_len = strlen(name);
    uint32_t off = 0;
    uint32_t prev_off = 0;
    bool have_prev = false;

    /* A whole 8-byte header must remain before it is read. */
    while (off + DIRENT_HEADER_SIZE <= limit) {
        uint32_t e_ino = le32_at(buf + off);
        uint32_t rec_len = le16_at(buf + off + 4u);
        uint32_t e_name_len = buf[off + 6u];

        if (!rec_len_ok(off, rec_len, e_name_len, limit)) {
            LOG_ERR("dir: corrupt rec_len %u at offset %u", rec_len, off);
            return -EIO;
        }

        if (e_ino != 0u && e_name_len == name_len &&
            memcmp(buf + off + DIRENT_HEADER_SIZE, name, name_len) == 0) {
            *ino = e_ino;
            if (have_prev) {
                /* The space joins the previous entry (coalesce). */
                uint32_t prev_len = le16_at(buf + prev_off + 4u);

                set_le16(buf + prev_off + 4u, (uint16_t)(prev_len + rec_len));
            } else {
                /* First entry of the block: only mark it unused. */
                set_le32(buf + off, 0u);
            }
            return 1;
        }

        prev_off = off;
        have_prev = true;
        off += rec_len;
    }
    /* The rec_len values must add up to exactly the usable size (1.4). */
    if (off != limit) {
        LOG_ERR("dir: records end at %u, not at %u", off, limit);
        return -EIO;
    }
    return 0;
}

int dir_remove(struct fs *fs, uint32_t dir_ino, const char *name, uint32_t *removed_ino)
{
    struct ext4_inode dir;
    uint32_t seed = 0;
    uint32_t nblocks = 0;
    uint32_t lblk = 0;
    uint8_t *buf = NULL;
    int found = 0;
    int rc = 0;

    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return -EINVAL;
    }

    rc = inode_read(fs, dir_ino, &dir);
    if (rc < 0) {
        return rc;
    }
    if (!inode_is_dir(&dir)) {
        return -ENOTDIR;
    }
    seed = dir_seed(fs, dir_ino, &dir);
    nblocks = (uint32_t)(inode_size(&dir) / fs->block_size);

    buf = malloc(fs->block_size);
    if (buf == NULL) {
        return -ENOMEM;
    }

    for (lblk = 0; lblk < nblocks && found == 0; lblk++) {
        uint64_t pblk = 0;
        uint32_t len = 0;

        rc = ext_map(fs, dir_ino, &dir, lblk, &pblk, &len);
        if (rc == 0 && pblk == 0u) {
            rc = -EIO;
        }
        if (rc == 0) {
            rc = read_dir_block(fs, seed, pblk, buf);
        }
        if (rc == 0) {
            found = remove_in_block(buf, usable_size(fs), name, removed_ino);
        }
        if (found < 0) {
            rc = found;
        }
        if (rc < 0) {
            free(buf);
            return rc;
        }
        if (found == 1) {
            rc = write_dir_block(fs, seed, pblk, buf);
        }
    }
    free(buf);
    if (rc < 0) {
        return rc;
    }
    if (found == 0) {
        return -ENOENT;
    }

    touch_dir(&dir);
    return inode_write(fs, dir_ino, &dir);
}

int dir_init(struct fs *fs, uint32_t dir_ino, struct ext4_inode *dir, uint32_t parent_ino)
{
    uint32_t inodes_per_group = le32(fs->sb.s_inodes_per_group);
    uint32_t group = (dir_ino - 1u) / inodes_per_group;
    uint32_t seed = dir_seed(fs, dir_ino, dir);
    uint64_t goal = group_first_block(fs, group);
    uint64_t blk = 0;
    uint32_t got = 0;
    uint8_t *buf = NULL;
    int rc = 0;

    /* Buffer, block, content, then the mapping: a failure before ext_insert frees the block. */
    buf = calloc(1, fs->block_size);
    if (buf == NULL) {
        return -ENOMEM;
    }
    /* The first block goes near the directory's inode. */
    rc = balloc(fs, goal, 1u, &blk, &got);
    if (rc < 0) {
        free(buf);
        return rc;
    }

    /* "." takes 12 bytes; ".." takes the rest of the usable space. */
    put_entry(buf, 0, dir_ino, needed(1u), ".", EXT4_FT_DIR);
    put_entry(buf, needed(1u), parent_ino, usable_size(fs) - needed(1u), "..", EXT4_FT_DIR);
    rc = write_dir_block(fs, seed, blk, buf);
    free(buf);
    if (rc == 0) {
        rc = ext_insert(fs, dir_ino, dir, 0u, 1u, blk);
    }
    if (rc < 0) {
        int frc = bfree(fs, blk, 1u);

        if (frc < 0) {
            LOG_ERR("dir: block %llu stays allocated after an error: %d",
                    (unsigned long long)blk, frc);
        }
        return rc;
    }

    set_le32(&dir->i_size_lo, fs->block_size);
    return 0;
}

static int count_other_entries(uint32_t ino, uint8_t file_type, const char *name,
                               size_t name_len, void *arg)
{
    uint32_t *count = (uint32_t *)arg;
    bool is_dot = name_len == 1u && name[0] == '.';
    bool is_dotdot = name_len == 2u && name[0] == '.' && name[1] == '.';

    (void)ino;
    (void)file_type;
    /* Compare by length: on disk a name can contain a NUL byte. */
    if (!is_dot && !is_dotdot) {
        *count = *count + 1u;
        /* One other entry is enough to know the answer. */
        return 1;
    }
    return 0;
}

int dir_is_empty(struct fs *fs, uint32_t dir_ino)
{
    uint32_t others = 0;
    int rc = dir_iterate(fs, dir_ino, count_other_entries, &others);

    if (rc < 0) {
        return rc;
    }
    if (others == 0u) {
        return 1;
    }
    return 0;
}

int dir_set_dotdot(struct fs *fs, uint32_t dir_ino, uint32_t new_parent)
{
    struct ext4_inode dir;
    uint32_t seed = 0;
    uint64_t pblk = 0;
    uint32_t len = 0;
    uint32_t dot_len = 0;
    uint8_t *buf = NULL;
    int rc = 0;

    rc = inode_read(fs, dir_ino, &dir);
    if (rc < 0) {
        return rc;
    }
    seed = dir_seed(fs, dir_ino, &dir);
    rc = ext_map(fs, dir_ino, &dir, 0u, &pblk, &len);
    if (rc == 0 && pblk == 0u) {
        rc = -EIO;
    }
    if (rc < 0) {
        return rc;
    }

    buf = malloc(fs->block_size);
    if (buf == NULL) {
        return -ENOMEM;
    }
    rc = read_dir_block(fs, seed, pblk, buf);

    /* The first entry is "." and the second is ".." (dir_init, mkfs). */
    if (rc == 0) {
        dot_len = le16_at(buf + 4u);
        if (dot_len < 12u || dot_len + 12u > usable_size(fs) || buf[dot_len + 6u] != 2u ||
            memcmp(buf + dot_len + DIRENT_HEADER_SIZE, "..", 2) != 0) {
            LOG_ERR("dir: no '..' entry in the first block of inode %u", dir_ino);
            rc = -EIO;
        }
    }
    if (rc == 0) {
        set_le32(buf + dot_len, new_parent);
        rc = write_dir_block(fs, seed, pblk, buf);
    }
    free(buf);
    return rc;
}
