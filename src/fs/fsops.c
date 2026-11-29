#include "fsops.h"
#include "byteorder.h"
#include "dir.h"
#include "ext4_disk.h"
#include "file.h"
#include "fs.h"
#include "inode.h"
#include "log.h"
#include "namei.h"
#include "super.h"

#include <string.h>
#include <sys/sysmacros.h>

/*
 * The *_extra time fields exist only if i_extra_isize (bytes after offset 128)
 * reaches past them: ctime_extra ends at 8, mtime_extra at 12, atime_extra at 16.
 */
#define EXTRA_ISIZE_CTIME 8u
#define EXTRA_ISIZE_MTIME 12u
#define EXTRA_ISIZE_ATIME 16u

/* Nanoseconds are stored in bits 2..31 of an *_extra field; bits 0..1 extend the epoch. */
static long extra_to_nsec(uint32_t extra)
{
    uint32_t nsec = extra >> 2;

    return (long)nsec;
}

/*
 * Seconds of an ext4 timestamp: the 32-bit base is signed (dates before 1970), and
 * bits 0..1 of the *_extra field add multiples of 2^32 seconds (ext4 documentation,
 * "Inode Timestamps").
 */
static time_t decode_seconds(uint32_t base, uint32_t extra, bool has_extra)
{
    int64_t seconds = (int64_t)(int32_t)base;
    int64_t epoch_bits = 0;

    if (has_extra) {
        epoch_bits = (int64_t)(extra & 3u);
        seconds = seconds + epoch_bits * 4294967296ll;
    }
    return (time_t)seconds;
}

/*
 * Device number of a character or block device inode. The old encoding is in
 * i_block[0] (8-bit major and minor); the new one in i_block[1] (Linux new_encode_dev).
 */
static dev_t decode_device(const struct ext4_inode *inode)
{
    uint32_t old_dev = le32(inode->i_block[0]);
    uint32_t new_dev = le32(inode->i_block[1]);
    uint32_t major_num = 0;
    uint32_t minor_num = 0;

    if (old_dev != 0u) {
        major_num = (old_dev >> 8) & 0xFFu;
        minor_num = old_dev & 0xFFu;
    } else {
        major_num = (new_dev & 0xFFF00u) >> 8;
        minor_num = (new_dev & 0xFFu) | ((new_dev >> 12) & 0xFFF00u);
    }
    return makedev(major_num, minor_num);
}

int fs_stat_ino(struct fs *fs, uint32_t ino, struct stat *st)
{
    struct ext4_inode inode;
    uint32_t uid_lo = 0;
    uint32_t uid_hi = 0;
    uint32_t gid_lo = 0;
    uint32_t gid_hi = 0;
    uint64_t blocks_lo = 0;
    uint64_t blocks_hi = 0;
    uint16_t extra_isize = 0;
    bool has_ctime_extra = false;
    bool has_mtime_extra = false;
    bool has_atime_extra = false;
    int rc = 0;

    rc = inode_read(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }

    memset(st, 0, sizeof(*st));
    st->st_ino = (ino_t)ino;
    st->st_mode = (mode_t)le16(inode.i_mode);
    st->st_nlink = (nlink_t)le16(inode.i_links_count);

    /* uid and gid are split into a low 16-bit and a high 16-bit field. */
    uid_lo = le16(inode.i_uid);
    uid_hi = le16(inode.l_i_uid_high);
    gid_lo = le16(inode.i_gid);
    gid_hi = le16(inode.l_i_gid_high);
    st->st_uid = (uid_t)(uid_lo | (uid_hi << 16));
    st->st_gid = (gid_t)(gid_lo | (gid_hi << 16));

    st->st_size = (off_t)inode_size(&inode);
    if (S_ISCHR(st->st_mode) || S_ISBLK(st->st_mode)) {
        st->st_rdev = decode_device(&inode);
    }

    /* i_blocks counts 512-byte units (1.1). */
    blocks_lo = le32(inode.i_blocks_lo);
    blocks_hi = le16(inode.l_i_blocks_high);
    st->st_blocks = (blkcnt_t)(blocks_lo | (blocks_hi << 32));
    if ((le32(inode.i_flags) & EXT4_HUGE_FILE_FL) != 0u) {
        /* huge_file: i_blocks counts file system blocks; st_blocks is in 512 bytes. */
        st->st_blocks = st->st_blocks * (blkcnt_t)(fs->block_size / 512u);
    }
    st->st_blksize = (blksize_t)fs->block_size;

    /* Each extension field is used only if i_extra_isize covers it. */
    extra_isize = le16(inode.i_extra_isize);
    has_ctime_extra = extra_isize >= EXTRA_ISIZE_CTIME;
    has_mtime_extra = extra_isize >= EXTRA_ISIZE_MTIME;
    has_atime_extra = extra_isize >= EXTRA_ISIZE_ATIME;
    st->st_ctim.tv_sec = decode_seconds(le32(inode.i_ctime), le32(inode.i_ctime_extra),
                                        has_ctime_extra);
    st->st_mtim.tv_sec = decode_seconds(le32(inode.i_mtime), le32(inode.i_mtime_extra),
                                        has_mtime_extra);
    st->st_atim.tv_sec = decode_seconds(le32(inode.i_atime), le32(inode.i_atime_extra),
                                        has_atime_extra);
    if (has_ctime_extra) {
        st->st_ctim.tv_nsec = extra_to_nsec(le32(inode.i_ctime_extra));
    }
    if (has_mtime_extra) {
        st->st_mtim.tv_nsec = extra_to_nsec(le32(inode.i_mtime_extra));
    }
    if (has_atime_extra) {
        st->st_atim.tv_nsec = extra_to_nsec(le32(inode.i_atime_extra));
    }

    return 0;
}

int fs_getattr(struct fs *fs, const char *path, struct stat *st)
{
    uint32_t ino = 0;
    int rc = 0;

    /* getattr is lstat: a symbolic link in the last component is not followed. */
    rc = namei(fs, path, EXT4_ROOT_INO, false, &ino);
    if (rc < 0) {
        return rc;
    }

    return fs_stat_ino(fs, ino, st);
}

struct readdir_ctx {
    fs_fill_dir_cb fill;
    void *arg;
};

static int readdir_entry_cb(uint32_t ino, uint8_t file_type, const char *name,
                            size_t name_len, void *arg)
{
    struct readdir_ctx *ctx = (struct readdir_ctx *)arg;

    (void)name_len;
    return ctx->fill(ctx->arg, name, ino, file_type);
}

int fs_readdir_ino(struct fs *fs, uint32_t ino, fs_fill_dir_cb fill, void *arg)
{
    struct readdir_ctx ctx;
    int rc = 0;

    ctx.fill = fill;
    ctx.arg = arg;
    rc = dir_iterate(fs, ino, readdir_entry_cb, &ctx);
    if (rc < 0) {
        return rc;
    }

    /* A positive value means the callback stopped early (buffer full); that is not an error. */
    return 0;
}

int fs_readdir(struct fs *fs, const char *path, fs_fill_dir_cb fill, void *arg)
{
    uint32_t ino = 0;
    int rc = namei(fs, path, EXT4_ROOT_INO, true, &ino);

    if (rc < 0) {
        return rc;
    }
    return fs_readdir_ino(fs, ino, fill, arg);
}

int fs_opendir(struct fs *fs, const char *path, uint32_t *ino)
{
    struct ext4_inode inode;
    int rc = namei(fs, path, EXT4_ROOT_INO, true, ino);

    if (rc < 0) {
        return rc;
    }
    rc = inode_read(fs, *ino, &inode);
    if (rc < 0) {
        return rc;
    }
    if (!inode_is_dir(&inode)) {
        return -ENOTDIR;
    }
    return 0;
}

int fs_open(struct fs *fs, const char *path, uint32_t *ino)
{
    struct ext4_inode inode;
    int rc = 0;

    rc = namei(fs, path, EXT4_ROOT_INO, true, ino);
    if (rc < 0) {
        return rc;
    }

    rc = inode_read(fs, *ino, &inode);
    if (rc < 0) {
        return rc;
    }
    if (inode_is_dir(&inode)) {
        return -EISDIR;
    }

    return 0;
}

ssize_t fs_read(struct fs *fs, uint32_t ino, char *buf, size_t size, off_t off)
{
    if (off < 0) {
        return -EINVAL;
    }

    return file_read(fs, ino, buf, size, (uint64_t)off);
}

int fs_readlink(struct fs *fs, const char *path, char *buf, size_t size)
{
    uint32_t ino = 0;
    int rc = 0;

    rc = namei(fs, path, EXT4_ROOT_INO, false, &ino);
    if (rc < 0) {
        return rc;
    }

    rc = do_readlink(fs, ino, buf, size);
    if (rc < 0) {
        return rc;
    }

    return 0;
}

int fs_statfs(struct fs *fs, struct statvfs *st)
{
    uint64_t blocks = sb_blocks_count(&fs->sb);
    uint64_t free_blocks = sb_free_blocks_count(&fs->sb);
    uint64_t reserved = sb_r_blocks_count(&fs->sb);
    uint64_t avail = 0;

    /* Blocks reserved for root are free but not available to normal users. */
    if (free_blocks > reserved) {
        avail = free_blocks - reserved;
    }

    memset(st, 0, sizeof(*st));
    st->f_bsize = fs->block_size;
    st->f_frsize = fs->block_size;
    st->f_blocks = (fsblkcnt_t)blocks;
    st->f_bfree = (fsblkcnt_t)free_blocks;
    st->f_bavail = (fsblkcnt_t)avail;
    st->f_files = (fsfilcnt_t)le32(fs->sb.s_inodes_count);
    st->f_ffree = (fsfilcnt_t)le32(fs->sb.s_free_inodes_count);
    st->f_favail = st->f_ffree;
    st->f_namemax = NAMEI_NAME_MAX;
    return 0;
}
