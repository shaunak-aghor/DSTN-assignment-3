#include "dir.h"
#include "bcache.h"
#include "blockdev.h"
#include "byteorder.h"
#include "csum.h"
#include "ext4_disk.h"
#include "extent.h"
#include "fs.h"
#include "inode.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>

static int dir_scan_block(const uint8_t *blk, size_t limit, dir_iter_cb cb, void *arg)
{
    size_t off = 0;

    while (off < limit) {
        const struct ext4_dir_entry_2 *de = NULL;
        uint32_t ino = 0;
        uint16_t rec_len = 0;
        uint8_t name_len = 0;
        char name[256];
        int rc = 0;

        if (off + 8u > limit) {
            LOG_ERR("dir: truncated entry at offset %zu", off);
            return -EIO;
        }

        de = (const struct ext4_dir_entry_2 *)(blk + off);
        ino = le32(de->inode);
        rec_len = le16(de->rec_len);
        name_len = de->name_len;

        if (rec_len < 8u || (rec_len & 3u) != 0u || off + (size_t)rec_len > limit) {
            LOG_ERR("dir: corrupt rec_len=%u at offset %zu", rec_len, off);
            return -EIO;
        }

        if (ino != 0u) {
            if (8u + (size_t)name_len > (size_t)rec_len) {
                LOG_ERR("dir: name_len=%u exceeds rec_len=%u", name_len, rec_len);
                return -EIO;
            }
            memcpy(name, de->name, name_len);
            name[name_len] = '\0';
            rc = cb(ino, de->file_type, name, name_len, arg);
            if (rc != 0) {
                return rc;
            }
        }

        off += (size_t)rec_len;
    }

    return 0;
}

int dir_iterate(struct fs *fs, uint32_t dir_ino, dir_iter_cb cb, void *arg)
{
    struct ext4_inode dir;
    uint64_t dsize = 0;
    uint32_t nblocks = 0;
    uint32_t lblk = 0;
    uint32_t seed = 0;
    size_t limit = 0;
    uint8_t *blk_buf = NULL;
    int rc = 0;

    rc = inode_read(fs, dir_ino, &dir);
    if (rc < 0) {
        return rc;
    }

    if (!inode_is_dir(&dir)) {
        return -ENOTDIR;
    }

    dsize = inode_size(&dir);
    nblocks = (uint32_t)(dsize / (uint64_t)fs->block_size);
    if (fs->has_csum) {
        seed = csum_inode_seed(fs->fs_seed, dir_ino, le32(dir.i_generation));
        limit = (size_t)fs->block_size - sizeof(struct ext4_dir_entry_tail);
    } else {
        limit = (size_t)fs->block_size;
    }

    blk_buf = malloc(fs->block_size);
    if (blk_buf == NULL) {
        return -ENOMEM;
    }

    for (lblk = 0u; lblk < nblocks; lblk++) {
        uint64_t pblk = 0;
        uint32_t ext_len = 0;

        rc = ext_map(fs, dir_ino, &dir, lblk, &pblk, &ext_len);
        if (rc < 0) {
            free(blk_buf);
            return rc;
        }
        if (pblk == 0u) {
            LOG_ERR("dir: unexpected hole in dir_ino=%u lblk=%u", dir_ino, lblk);
            free(blk_buf);
            return -EIO;
        }

        rc = bc_read(fs, pblk, blk_buf);
        if (rc < 0) {
            free(blk_buf);
            return rc;
        }

        if (fs->has_csum && !csum_dirblk_verify(seed, blk_buf, fs->block_size)) {
            LOG_ERR("dir: checksum mismatch at dir_ino=%u pblk=%llu",
                    dir_ino, (unsigned long long)pblk);
            free(blk_buf);
            return -EIO;
        }

        rc = dir_scan_block(blk_buf, limit, cb, arg);
        if (rc != 0) {
            free(blk_buf);
            return rc;
        }
    }

    free(blk_buf);
    return 0;
}

struct lookup_ctx {
    const char *target;
    size_t target_len;
    uint32_t found_ino;
    bool found;
};

static int lookup_cb(uint32_t ino, uint8_t file_type, const char *name,
                     size_t name_len, void *arg)
{
    struct lookup_ctx *ctx = (struct lookup_ctx *)arg;

    (void)file_type;

    if (name_len == ctx->target_len && memcmp(name, ctx->target, name_len) == 0) {
        ctx->found_ino = ino;
        ctx->found = true;
        return 1;
    }

    return 0;
}

int dir_lookup(struct fs *fs, uint32_t dir_ino, const char *name, uint32_t *out_ino)
{
    struct lookup_ctx ctx;
    int rc = 0;

    if (name == NULL || name[0] == '\0') {
        return -EINVAL;
    }

    ctx.target = name;
    ctx.target_len = strlen(name);
    ctx.found_ino = 0u;
    ctx.found = false;

    rc = dir_iterate(fs, dir_ino, lookup_cb, &ctx);
    if (rc < 0) {
        return rc;
    }

    if (ctx.found) {
        *out_ino = ctx.found_ino;
        return 0;
    }

    return -ENOENT;
}
