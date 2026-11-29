#include "fuse_ops.h"
#include "common.h"
#include "ext4_disk.h"
#include "fs.h"
#include "fsops.h"
#include "log.h"

#include <string.h>
#include <sys/stat.h>

/* The mounted file system, passed to fuse_main as user data (see main.c). */
static struct fs *current_fs(void)
{
    struct fuse_context *ctx = fuse_get_context();

    return (struct fs *)ctx->private_data;
}

static void *ext4_init(struct fuse_conn_info *conn, struct fuse_config *cfg)
{
    struct fuse_context *ctx = fuse_get_context();

    (void)conn;
    LOG_DEBUG("init");

    /* st_ino is our ext4 inode number; no kernel caching, so every call reaches us. */
    cfg->use_ino = 1;
    cfg->attr_timeout = 0;
    cfg->entry_timeout = 0;
    cfg->negative_timeout = 0;
    cfg->direct_io = 1;

    return ctx->private_data;
}

static void ext4_destroy(void *private_data)
{
    struct fs *fs = (struct fs *)private_data;

    LOG_DEBUG("destroy");
    fs_unmount(fs);
}

static int ext4_getattr(const char *path, struct stat *st, struct fuse_file_info *fi)
{
    int rc = 0;

    (void)fi;
    LOG_DEBUG("getattr path=%s", path);
    rc = fs_getattr(current_fs(), path, st);
    LOG_DEBUG("getattr path=%s -> %d", path, rc);
    return rc;
}

/* Convert an ext4 directory entry type (EXT4_FT_*) to the S_IF* type bits. */
static mode_t file_type_to_mode(uint8_t file_type)
{
    if (file_type == EXT4_FT_REG_FILE) {
        return S_IFREG;
    }
    if (file_type == EXT4_FT_DIR) {
        return S_IFDIR;
    }
    if (file_type == EXT4_FT_SYMLINK) {
        return S_IFLNK;
    }
    if (file_type == EXT4_FT_CHRDEV) {
        return S_IFCHR;
    }
    if (file_type == EXT4_FT_BLKDEV) {
        return S_IFBLK;
    }
    if (file_type == EXT4_FT_FIFO) {
        return S_IFIFO;
    }
    if (file_type == EXT4_FT_SOCK) {
        return S_IFSOCK;
    }
    return 0;
}

struct fill_ctx {
    void *buf;
    fuse_fill_dir_t filler;
};

static int fill_one_entry(void *arg, const char *name, uint32_t ino, uint8_t file_type)
{
    struct fill_ctx *ctx = (struct fill_ctx *)arg;
    struct stat st;

    memset(&st, 0, sizeof(st));
    st.st_ino = (ino_t)ino;
    st.st_mode = file_type_to_mode(file_type);

    /* filler returns 1 when the kernel buffer is full; stop the iteration then. */
    return ctx->filler(ctx->buf, name, &st, 0, 0);
}

static int ext4_readdir(const char *path, void *buf, fuse_fill_dir_t filler, off_t off,
                        struct fuse_file_info *fi, enum fuse_readdir_flags flags)
{
    struct fill_ctx ctx;
    int rc = 0;

    (void)off;
    (void)fi;
    (void)flags;
    LOG_DEBUG("readdir path=%s", path);

    ctx.buf = buf;
    ctx.filler = filler;
    rc = fs_readdir(current_fs(), path, fill_one_entry, &ctx);

    LOG_DEBUG("readdir path=%s -> %d", path, rc);
    return rc;
}

static int ext4_open(const char *path, struct fuse_file_info *fi)
{
    uint32_t ino = 0;
    int rc = 0;

    LOG_DEBUG("open path=%s flags=0x%x", path, (unsigned)fi->flags);
    rc = fs_open(current_fs(), path, &ino);
    if (rc == 0) {
        /* Remember the inode, so read does not resolve the path again. */
        fi->fh = ino;
    }
    LOG_DEBUG("open path=%s -> %d (ino %u)", path, rc, ino);
    return rc;
}

static int ext4_read(const char *path, char *buf, size_t size, off_t off,
                     struct fuse_file_info *fi)
{
    uint32_t ino = (uint32_t)fi->fh;
    ssize_t got = 0;

    LOG_DEBUG("read path=%s ino=%u size=%zu off=%lld", path, ino, size, (long long)off);
    got = fs_read(current_fs(), ino, buf, size, off);
    LOG_DEBUG("read path=%s -> %zd", path, got);
    return (int)got;
}

static int ext4_readlink(const char *path, char *buf, size_t size)
{
    int rc = 0;

    LOG_DEBUG("readlink path=%s", path);
    rc = fs_readlink(current_fs(), path, buf, size);
    LOG_DEBUG("readlink path=%s -> %d", path, rc);
    return rc;
}

static int ext4_statfs(const char *path, struct statvfs *st)
{
    int rc = 0;

    LOG_DEBUG("statfs path=%s", path);
    rc = fs_statfs(current_fs(), st);
    LOG_DEBUG("statfs path=%s -> %d", path, rc);
    return rc;
}

static const struct fuse_operations ops = {
    .init = ext4_init,
    .destroy = ext4_destroy,
    .getattr = ext4_getattr,
    .readdir = ext4_readdir,
    .open = ext4_open,
    .read = ext4_read,
    .readlink = ext4_readlink,
    .statfs = ext4_statfs,
};

const struct fuse_operations *ext4_fuse_ops(void)
{
    return &ops;
}
