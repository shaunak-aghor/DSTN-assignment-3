#include "fuse_ops.h"
#include "common.h"
#include "ext4_disk.h"
#include "fs.h"
#include "fsops.h"
#include "log.h"

#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>

/* A path for log messages; NULL (an unlinked open file) is shown as "-". */
static const char *show(const char *path)
{
    if (path == NULL) {
        return "-";
    }
    return path;
}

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

    /*
     * hard_remove stays off: in the high-level API an unlinked open file has no path,
     * and fstat on it fails with ESTALE inside libfuse. libfuse instead renames such
     * a file to .fuse_hidden* and unlinks it at the last close (see docs/PLAN.md).
     */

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

    LOG_DEBUG("getattr path=%s", show(path));
    if (fi != NULL) {
        /* fstat on an open file: use its inode (the name may be gone already). */
        rc = fs_stat_ino(current_fs(), (uint32_t)fi->fh, st);
    } else {
        rc = fs_getattr(current_fs(), path, st);
    }
    LOG_DEBUG("getattr path=%s -> %d", show(path), rc);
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

static int ext4_opendir(const char *path, struct fuse_file_info *fi)
{
    uint32_t ino = 0;
    int rc = 0;

    LOG_DEBUG("opendir path=%s", show(path));
    rc = fs_opendir(current_fs(), path, &ino);
    if (rc == 0) {
        fi->fh = ino;
    }
    LOG_DEBUG("opendir path=%s -> %d (ino %u)", show(path), rc, ino);
    return rc;
}

static int ext4_readdir(const char *path, void *buf, fuse_fill_dir_t filler, off_t off,
                        struct fuse_file_info *fi, enum fuse_readdir_flags flags)
{
    struct fill_ctx ctx;
    int rc = 0;

    (void)off;
    (void)flags;
    LOG_DEBUG("readdir path=%s", show(path));

    ctx.buf = buf;
    ctx.filler = filler;
    /* opendir stored the directory's inode in the handle (path may be NULL). */
    rc = fs_readdir_ino(current_fs(), (uint32_t)fi->fh, fill_one_entry, &ctx);

    LOG_DEBUG("readdir path=%s -> %d", show(path), rc);
    return rc;
}

static int ext4_open(const char *path, struct fuse_file_info *fi)
{
    uint32_t ino = 0;
    int rc = 0;

    LOG_DEBUG("open path=%s flags=0x%x", show(path), (unsigned)fi->flags);
    rc = fs_open(current_fs(), path, &ino);
    if (rc == 0) {
        /* Remember the inode, so read does not resolve the path again. */
        fi->fh = ino;
    }

    /* libfuse 3 passes O_TRUNC to open ("atomic O_TRUNC"), so empty the file here. */
    if (rc == 0 && (fi->flags & O_TRUNC) != 0 && (fi->flags & O_ACCMODE) != O_RDONLY) {
        rc = fs_truncate(current_fs(), ino, 0);
    }
    /* Only an open that succeeds is counted: FUSE calls release only for those. */
    if (rc == 0) {
        rc = fs_file_opened(current_fs(), ino);
    }
    LOG_DEBUG("open path=%s -> %d (ino %u)", show(path), rc, ino);
    return rc;
}

static int ext4_read(const char *path, char *buf, size_t size, off_t off,
                     struct fuse_file_info *fi)
{
    uint32_t ino = (uint32_t)fi->fh;
    ssize_t got = 0;

    LOG_DEBUG("read path=%s ino=%u size=%zu off=%lld", show(path), ino, size, (long long)off);
    got = fs_read(current_fs(), ino, buf, size, off);
    LOG_DEBUG("read path=%s -> %zd", show(path), got);
    return (int)got;
}

static int ext4_readlink(const char *path, char *buf, size_t size)
{
    int rc = 0;

    LOG_DEBUG("readlink path=%s", show(path));
    rc = fs_readlink(current_fs(), path, buf, size);
    LOG_DEBUG("readlink path=%s -> %d", show(path), rc);
    return rc;
}

static int ext4_statfs(const char *path, struct statvfs *st)
{
    int rc = 0;

    LOG_DEBUG("statfs path=%s", show(path));
    rc = fs_statfs(current_fs(), st);
    LOG_DEBUG("statfs path=%s -> %d", show(path), rc);
    return rc;
}

/* The uid and gid of the process that made the request. */
static struct fs_caller current_caller(void)
{
    struct fuse_context *ctx = fuse_get_context();
    struct fs_caller who;

    who.uid = (uint32_t)ctx->uid;
    who.gid = (uint32_t)ctx->gid;
    return who;
}

static int ext4_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    struct fs_caller who = current_caller();
    uint32_t ino = 0;
    int rc = 0;

    LOG_DEBUG("create path=%s mode=0%o", show(path), (unsigned)mode);
    rc = fs_create(current_fs(), path, (uint32_t)mode, &who, &ino);
    if (rc == 0) {
        fi->fh = ino;
        rc = fs_file_opened(current_fs(), ino);
    }
    LOG_DEBUG("create path=%s -> %d (ino %u)", show(path), rc, ino);
    return rc;
}

static int ext4_mkdir(const char *path, mode_t mode)
{
    struct fs_caller who = current_caller();
    int rc = 0;

    LOG_DEBUG("mkdir path=%s mode=0%o", show(path), (unsigned)mode);
    rc = fs_mkdir(current_fs(), path, (uint32_t)mode, &who);
    LOG_DEBUG("mkdir path=%s -> %d", show(path), rc);
    return rc;
}

static int ext4_unlink(const char *path)
{
    int rc = 0;

    LOG_DEBUG("unlink path=%s", show(path));
    rc = fs_unlink(current_fs(), path);
    LOG_DEBUG("unlink path=%s -> %d", show(path), rc);
    return rc;
}

static int ext4_rmdir(const char *path)
{
    int rc = 0;

    LOG_DEBUG("rmdir path=%s", show(path));
    rc = fs_rmdir(current_fs(), path);
    LOG_DEBUG("rmdir path=%s -> %d", show(path), rc);
    return rc;
}

static int ext4_write(const char *path, const char *buf, size_t size, off_t off,
                      struct fuse_file_info *fi)
{
    uint32_t ino = (uint32_t)fi->fh;
    ssize_t done = 0;

    LOG_DEBUG("write path=%s ino=%u size=%zu off=%lld", show(path), ino, size, (long long)off);
    done = fs_write(current_fs(), ino, buf, size, off);
    LOG_DEBUG("write path=%s -> %zd", show(path), done);
    return (int)done;
}

static int ext4_truncate(const char *path, off_t size, struct fuse_file_info *fi)
{
    uint32_t ino = 0;
    int rc = 0;

    LOG_DEBUG("truncate path=%s size=%lld", show(path), (long long)size);
    if (fi != NULL) {
        ino = (uint32_t)fi->fh;
    } else {
        rc = fs_open(current_fs(), path, &ino);
    }
    if (rc == 0) {
        rc = fs_truncate(current_fs(), ino, size);
    }
    LOG_DEBUG("truncate path=%s -> %d", show(path), rc);
    return rc;
}

static int ext4_link(const char *from, const char *to)
{
    int rc = 0;

    LOG_DEBUG("link from=%s to=%s", from, to);
    rc = fs_link(current_fs(), from, to);
    LOG_DEBUG("link from=%s to=%s -> %d", from, to, rc);
    return rc;
}

static int ext4_symlink(const char *target, const char *link_path)
{
    struct fs_caller who = current_caller();
    int rc = 0;

    LOG_DEBUG("symlink target=%s path=%s", target, link_path);
    rc = fs_symlink(current_fs(), target, link_path, &who);
    LOG_DEBUG("symlink path=%s -> %d", link_path, rc);
    return rc;
}

static int ext4_rename(const char *from, const char *to, unsigned int flags)
{
    int rc = 0;

    LOG_DEBUG("rename from=%s to=%s flags=0x%x", from, to, flags);
    rc = fs_rename(current_fs(), from, to, (uint32_t)flags);
    LOG_DEBUG("rename from=%s to=%s -> %d", from, to, rc);
    return rc;
}

static int ext4_chmod(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    int rc = 0;

    (void)fi;
    LOG_DEBUG("chmod path=%s mode=0%o", show(path), (unsigned)mode);
    if (path == NULL) {
        /* Changing an unlinked open file by its handle is not supported. */
        rc = -ESTALE;
    } else {
        rc = fs_chmod(current_fs(), path, (uint32_t)mode);
    }
    LOG_DEBUG("chmod path=%s -> %d", show(path), rc);
    return rc;
}

static int ext4_chown(const char *path, uid_t uid, gid_t gid, struct fuse_file_info *fi)
{
    int rc = 0;

    (void)fi;
    LOG_DEBUG("chown path=%s uid=%d gid=%d", show(path), (int)uid, (int)gid);
    if (path == NULL) {
        /* Changing an unlinked open file by its handle is not supported. */
        rc = -ESTALE;
    } else {
        rc = fs_chown(current_fs(), path, (uint32_t)uid, (uint32_t)gid);
    }
    LOG_DEBUG("chown path=%s -> %d", show(path), rc);
    return rc;
}

static int ext4_utimens(const char *path, const struct timespec tv[2],
                        struct fuse_file_info *fi)
{
    int rc = 0;

    (void)fi;
    LOG_DEBUG("utimens path=%s", show(path));
    if (path == NULL) {
        /* Changing an unlinked open file by its handle is not supported. */
        rc = -ESTALE;
    } else {
        rc = fs_utimens(current_fs(), path, tv);
    }
    LOG_DEBUG("utimens path=%s -> %d", show(path), rc);
    return rc;
}

static int ext4_release(const char *path, struct fuse_file_info *fi)
{
    uint32_t ino = (uint32_t)fi->fh;
    int rc = 0;

    LOG_DEBUG("release path=%s ino=%u", show(path), ino);
    rc = fs_release(current_fs(), ino);
    LOG_DEBUG("release ino=%u -> %d", ino, rc);
    return rc;
}

static const struct fuse_operations ops = {
    .init = ext4_init,
    .destroy = ext4_destroy,
    .getattr = ext4_getattr,
    .opendir = ext4_opendir,
    .readdir = ext4_readdir,
    .open = ext4_open,
    .read = ext4_read,
    .readlink = ext4_readlink,
    .statfs = ext4_statfs,
    .create = ext4_create,
    .mkdir = ext4_mkdir,
    .unlink = ext4_unlink,
    .rmdir = ext4_rmdir,
    .write = ext4_write,
    .truncate = ext4_truncate,
    .link = ext4_link,
    .symlink = ext4_symlink,
    .rename = ext4_rename,
    .chmod = ext4_chmod,
    .chown = ext4_chown,
    .utimens = ext4_utimens,
    .release = ext4_release,
};

const struct fuse_operations *ext4_fuse_ops(void)
{
    return &ops;
}
