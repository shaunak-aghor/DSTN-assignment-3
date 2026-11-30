#include "backup.h"
#include "bitmap.h"
#include "blockdev.h"
#include "byteorder.h"
#include "crc32c.h"
#include "ext4_disk.h"
#include "extent.h"
#include "fs.h"
#include "inode.h"
#include "jbd2_disk.h"
#include "log.h"
#include "super.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define EXT4BACKUP_MAGIC   0x424B5031u /* "BKP1" */
#define EXT4BACKUP_VERSION 1u

struct backup_header {
    uint32_t magic;
    uint32_t version;
    uint32_t block_size;
    uint32_t run_count;
    uint64_t blocks_count;
    uint8_t uuid[16];
};

struct backup_run {
    uint64_t start;
    uint32_t len;
    uint32_t reserved;
};

_Static_assert(sizeof(struct backup_header) == 40, "backup_header must be 40 bytes");
_Static_assert(sizeof(struct backup_run) == 16, "backup_run must be 16 bytes");

struct run_list {
    struct backup_run *items;
    size_t count;
    size_t cap;
};

static int write_all_crc(int fd, const void *buf, size_t len, uint32_t *crc)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;

    while (done < len) {
        ssize_t n = write(fd, p + done, len - done);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -errno;
        }
        if (n == 0) {
            return -EIO;
        }
        done += (size_t)n;
    }

    if (crc != NULL) {
        *crc = crc32c(*crc, buf, len);
    }
    return 0;
}

static int read_all(int fd, void *buf, size_t len)
{
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;

    while (done < len) {
        ssize_t n = read(fd, p + done, len - done);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -errno;
        }
        if (n == 0) {
            return -EIO;
        }
        done += (size_t)n;
    }

    return 0;
}

static int backup_check_journal_empty(struct fs *fs)
{
    uint32_t compat = le32(fs->sb.s_feature_compat);
    uint32_t incompat = le32(fs->sb.s_feature_incompat);
    uint32_t jnl_ino = le32(fs->sb.s_journal_inum);
    struct ext4_inode inode;
    uint64_t pblk = 0;
    uint32_t ext_len = 0;
    uint8_t *blk = NULL;
    journal_superblock_t jsb;
    int rc = 0;

    if ((incompat & EXT4_FEATURE_INCOMPAT_RECOVER) != 0u) {
        LOG_ERR("backup: filesystem needs journal recovery");
        return -EBUSY;
    }

    if ((compat & EXT4_FEATURE_COMPAT_HAS_JOURNAL) == 0u || jnl_ino == 0u) {
        return 0;
    }

    rc = inode_read(fs, jnl_ino, &inode);
    if (rc < 0) {
        return rc;
    }

    rc = ext_map(fs, jnl_ino, &inode, 0u, &pblk, &ext_len);
    if (rc < 0) {
        return rc;
    }
    if (pblk == 0u) {
        LOG_ERR("backup: journal superblock block is unmapped");
        return -EIO;
    }

    blk = malloc(fs->block_size);
    if (blk == NULL) {
        return -ENOMEM;
    }

    rc = bdev_read(&fs->dev, pblk, blk);
    if (rc < 0) {
        free(blk);
        return rc;
    }

    memcpy(&jsb, blk, sizeof(jsb));
    free(blk);

    if (be32(jsb.s_header.h_magic) != JBD2_MAGIC_NUMBER) {
        LOG_ERR("backup: bad journal magic 0x%08x", be32(jsb.s_header.h_magic));
        return -EIO;
    }

    if (be32(jsb.s_start) != 0u) {
        LOG_ERR("backup: journal is not empty (s_start=%u)", be32(jsb.s_start));
        return -EBUSY;
    }

    return 0;
}

static int run_list_push(struct run_list *runs, uint64_t start, uint32_t len)
{
    struct backup_run *grown = NULL;
    size_t new_cap = 0;
    struct backup_run *slot = NULL;

    if (runs->count == runs->cap) {
        new_cap = (runs->cap == 0u) ? 64u : runs->cap * 2u;
        grown = realloc(runs->items, new_cap * sizeof(*grown));
        if (grown == NULL) {
            return -ENOMEM;
        }
        runs->items = grown;
        runs->cap = new_cap;
    }

    slot = &runs->items[runs->count];
    memset(slot, 0, sizeof(*slot));
    set_le64(&slot->start, start);
    set_le32(&slot->len, len);
    runs->count++;
    return 0;
}

static int collect_used_runs(struct fs *fs, struct run_list *runs)
{
    uint8_t *bmp = malloc(fs->block_size);
    bool active = false;
    uint64_t cur_start = 0;
    uint32_t cur_len = 0;
    uint32_t g = 0;
    int rc = 0;

    if (bmp == NULL) {
        return -ENOMEM;
    }

    for (g = 0u; g < fs->n_groups; g++) {
        uint32_t first = group_first_block(fs, g);
        uint32_t count = group_block_count(fs, g);
        uint32_t i = 0;

        rc = bmp_load_block(fs, g, bmp);
        if (rc < 0) {
            free(bmp);
            return rc;
        }

        for (i = 0u; i < count; i++) {
            uint64_t blk = (uint64_t)first + (uint64_t)i;

            if (!bmp_test(bmp, i)) {
                continue;
            }
            if (active && cur_start + (uint64_t)cur_len == blk && cur_len < UINT32_MAX) {
                cur_len++;
                continue;
            }
            if (active) {
                rc = run_list_push(runs, cur_start, cur_len);
                if (rc < 0) {
                    free(bmp);
                    return rc;
                }
            }
            active = true;
            cur_start = blk;
            cur_len = 1u;
        }
    }

    if (active) {
        rc = run_list_push(runs, cur_start, cur_len);
    }

    free(bmp);
    return rc;
}

static int write_backup_file(struct fs *fs, const struct run_list *runs, const char *out_path)
{
    struct backup_header hdr;
    uint8_t *blk_buf = NULL;
    uint8_t csum_buf[4];
    uint32_t crc = ~0u;
    size_t r = 0;
    int fd = -1;
    int rc = 0;

    blk_buf = malloc(fs->block_size);
    if (blk_buf == NULL) {
        return -ENOMEM;
    }

    fd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        free(blk_buf);
        return -errno;
    }

    memset(&hdr, 0, sizeof(hdr));
    set_le32(&hdr.magic, EXT4BACKUP_MAGIC);
    set_le32(&hdr.version, EXT4BACKUP_VERSION);
    set_le32(&hdr.block_size, fs->block_size);
    set_le32(&hdr.run_count, (uint32_t)runs->count);
    set_le64(&hdr.blocks_count, sb_blocks_count(&fs->sb));
    memcpy(hdr.uuid, fs->sb.s_uuid, sizeof(hdr.uuid));

    rc = write_all_crc(fd, &hdr, sizeof(hdr), &crc);
    if (rc < 0) {
        goto fail;
    }

    if (runs->count > 0u) {
        rc = write_all_crc(fd, runs->items, runs->count * sizeof(struct backup_run), &crc);
        if (rc < 0) {
            goto fail;
        }
    }

    for (r = 0u; r < runs->count; r++) {
        uint64_t start = le64(runs->items[r].start);
        uint32_t len = le32(runs->items[r].len);
        uint32_t i = 0;

        for (i = 0u; i < len; i++) {
            rc = bdev_read(&fs->dev, start + (uint64_t)i, blk_buf);
            if (rc < 0) {
                goto fail;
            }
            rc = write_all_crc(fd, blk_buf, fs->block_size, &crc);
            if (rc < 0) {
                goto fail;
            }
        }
    }

    set_le32(csum_buf, crc);
    rc = write_all_crc(fd, csum_buf, sizeof(csum_buf), NULL);
    if (rc < 0) {
        goto fail;
    }

    if (fsync(fd) < 0) {
        rc = -errno;
        goto fail;
    }

    close(fd);
    free(blk_buf);
    return 0;

fail:
    close(fd);
    unlink(out_path);
    free(blk_buf);
    return rc;
}

int backup_save(struct fs *fs, const char *out_path)
{
    struct run_list runs;
    int rc = 0;

    if (fs == NULL || out_path == NULL) {
        return -EINVAL;
    }

    rc = backup_check_journal_empty(fs);
    if (rc < 0) {
        return rc;
    }

    memset(&runs, 0, sizeof(runs));
    rc = collect_used_runs(fs, &runs);
    if (rc < 0) {
        free(runs.items);
        return rc;
    }

    if (runs.count > UINT32_MAX) {
        free(runs.items);
        return -EOVERFLOW;
    }

    rc = write_backup_file(fs, &runs, out_path);
    free(runs.items);
    return rc;
}

static int verify_backup_checksum(int fd, uint64_t file_size)
{
    uint8_t buf[4096];
    uint8_t tail[4];
    uint64_t payload_len = 0;
    uint64_t done = 0;
    uint32_t crc = ~0u;
    uint32_t stored = 0;
    int rc = 0;

    if (file_size < sizeof(struct backup_header) + sizeof(tail)) {
        return -EIO;
    }

    if (lseek(fd, 0, SEEK_SET) < 0) {
        return -errno;
    }

    payload_len = file_size - sizeof(tail);
    while (done < payload_len) {
        size_t chunk = sizeof(buf);

        if (payload_len - done < (uint64_t)chunk) {
            chunk = (size_t)(payload_len - done);
        }
        rc = read_all(fd, buf, chunk);
        if (rc < 0) {
            return rc;
        }
        crc = crc32c(crc, buf, chunk);
        done += (uint64_t)chunk;
    }

    rc = read_all(fd, tail, sizeof(tail));
    if (rc < 0) {
        return rc;
    }

    stored = le32_at(tail);
    if (crc != stored) {
        LOG_ERR("backup: checksum mismatch (computed=0x%08x stored=0x%08x)", crc, stored);
        return -EIO;
    }

    return 0;
}

static int validate_backup_runs(const struct backup_run *runs, uint32_t run_count,
                                uint64_t blocks_count, uint32_t block_size,
                                uint64_t file_size)
{
    uint64_t total_blocks = 0;
    uint64_t expected_size = 0;
    uint32_t r = 0;

    for (r = 0u; r < run_count; r++) {
        uint64_t start = le64(runs[r].start);
        uint32_t len = le32(runs[r].len);

        if (len == 0u || start >= blocks_count || (uint64_t)len > blocks_count - start) {
            LOG_ERR("backup: out-of-range run %u (start=%llu len=%u)",
                    r, (unsigned long long)start, len);
            return -EIO;
        }
        total_blocks += (uint64_t)len;
    }

    expected_size = (uint64_t)sizeof(struct backup_header) +
                    (uint64_t)run_count * (uint64_t)sizeof(struct backup_run) +
                    total_blocks * (uint64_t)block_size + 4u;
    if (expected_size != file_size) {
        LOG_ERR("backup: size mismatch (expected=%llu actual=%llu)",
                (unsigned long long)expected_size, (unsigned long long)file_size);
        return -EIO;
    }

    return 0;
}

static int restore_runs_to_image(int bfd, const struct backup_run *runs, uint32_t run_count,
                                 uint32_t block_size, uint64_t blocks_count,
                                 const char *image_path)
{
    uint64_t img_bytes = blocks_count * (uint64_t)block_size;
    uint8_t *blk_buf = NULL;
    int ifd = -1;
    uint32_t r = 0;
    int rc = 0;

    blk_buf = malloc(block_size);
    if (blk_buf == NULL) {
        return -ENOMEM;
    }

    ifd = open(image_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (ifd < 0) {
        free(blk_buf);
        return -errno;
    }

    if (ftruncate(ifd, (off_t)img_bytes) < 0) {
        rc = -errno;
        goto fail;
    }

    for (r = 0u; r < run_count; r++) {
        uint64_t start = le64(runs[r].start);
        uint32_t len = le32(runs[r].len);
        off_t target_off = (off_t)(start * (uint64_t)block_size);
        uint32_t i = 0;

        if (lseek(ifd, target_off, SEEK_SET) < 0) {
            rc = -errno;
            goto fail;
        }

        for (i = 0u; i < len; i++) {
            rc = read_all(bfd, blk_buf, block_size);
            if (rc < 0) {
                goto fail;
            }
            rc = write_all_crc(ifd, blk_buf, block_size, NULL);
            if (rc < 0) {
                goto fail;
            }
        }
    }

    if (fsync(ifd) < 0) {
        rc = -errno;
        goto fail;
    }

    close(ifd);
    free(blk_buf);
    return 0;

fail:
    close(ifd);
    free(blk_buf);
    return rc;
}

int backup_restore(const char *backup_path, const char *image_path)
{
    int bfd = -1;
    struct stat st;
    struct backup_header hdr;
    struct backup_run *runs = NULL;
    struct fs fs;
    uint32_t block_size = 0;
    uint32_t run_count = 0;
    uint64_t blocks_count = 0;
    size_t runs_bytes = 0;
    int rc = 0;

    if (backup_path == NULL || image_path == NULL) {
        return -EINVAL;
    }

    bfd = open(backup_path, O_RDONLY);
    if (bfd < 0) {
        return -errno;
    }

    if (fstat(bfd, &st) < 0) {
        rc = -errno;
        close(bfd);
        return rc;
    }

    rc = verify_backup_checksum(bfd, (uint64_t)st.st_size);
    if (rc < 0) {
        close(bfd);
        return rc;
    }

    if (lseek(bfd, 0, SEEK_SET) < 0) {
        rc = -errno;
        close(bfd);
        return rc;
    }

    rc = read_all(bfd, &hdr, sizeof(hdr));
    if (rc < 0) {
        close(bfd);
        return rc;
    }

    block_size = le32(hdr.block_size);
    run_count = le32(hdr.run_count);
    blocks_count = le64(hdr.blocks_count);
    if (le32(hdr.magic) != EXT4BACKUP_MAGIC || le32(hdr.version) != EXT4BACKUP_VERSION ||
        block_size != BDEV_BLOCK_SIZE || blocks_count == 0u) {
        LOG_ERR("backup: invalid header");
        close(bfd);
        return -EINVAL;
    }

    runs_bytes = (size_t)run_count * sizeof(struct backup_run);
    if (runs_bytes > 0u) {
        runs = malloc(runs_bytes);
        if (runs == NULL) {
            close(bfd);
            return -ENOMEM;
        }
        rc = read_all(bfd, runs, runs_bytes);
        if (rc < 0) {
            free(runs);
            close(bfd);
            return rc;
        }
    }

    rc = validate_backup_runs(runs, run_count, blocks_count, block_size, (uint64_t)st.st_size);
    if (rc < 0) {
        free(runs);
        close(bfd);
        return rc;
    }

    rc = restore_runs_to_image(bfd, runs, run_count, block_size, blocks_count, image_path);
    free(runs);
    close(bfd);
    if (rc < 0) {
        return rc;
    }

    rc = fs_mount(&fs, image_path, true);
    if (rc < 0) {
        return rc;
    }

    if (memcmp(fs.sb.s_uuid, hdr.uuid, sizeof(hdr.uuid)) != 0) {
        LOG_ERR("backup: restored superblock UUID mismatch");
        fs_unmount(&fs);
        return -EIO;
    }

    fs_unmount(&fs);
    return 0;
}
