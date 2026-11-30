#define FUSE_USE_VERSION 31

#include <fcntl.h>
#include <fuse.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/statvfs.h>

#include "ops.h"
#include "dir.h"
#include "disk.h"
#include "journal.h"

/* Every callback that changes the image ends with fs_done: one operation, one transaction. */

/* Print "what path: ok" or "what path: error message" and pass the result on. */
static int report(int rc, const char *what, const char *path)
{
    fprintf(stderr, "%s %s: %s\n", what, path, rc < 0 ? strerror(-rc) : "ok");
    return rc;
}

static uid_t caller_uid(void) { return fuse_get_context()->uid; }
static gid_t caller_gid(void) { return fuse_get_context()->gid; }

static int x_getattr(const char *path, struct stat *st, struct fuse_file_info *fi)
{
    (void)fi;
    return op_getattr(path, st);
}

struct fill {
    void *buf;
    fuse_fill_dir_t filler;
};

static int fill_cb(const char *name, uint32_t ino, void *arg)
{
    struct fill *f = arg;

    (void)ino;
    f->filler(f->buf, name, NULL, 0, 0);
    return 0;
}

static int x_readdir(const char *path, void *buf, fuse_fill_dir_t filler, off_t off,
                     struct fuse_file_info *fi, enum fuse_readdir_flags flags)
{
    struct fill f = {buf, filler};
    uint32_t ino;
    int rc = resolve(path, &ino);

    (void)off;
    (void)fi;
    (void)flags;
    if (rc < 0)
        return rc;
    return dir_iter(ino, fill_cb, &f);
}

static int x_open(const char *path, struct fuse_file_info *fi)
{
    uint32_t ino;

    if (fi->flags & O_TRUNC)
        return report(fs_done(op_truncate(path, 0)), "open and empty file", path);
    return report(resolve(path, &ino), "open file", path);
}

static int x_read(const char *path, char *buf, size_t size, off_t off, struct fuse_file_info *fi)
{
    int rc = op_read(path, buf, size, off);

    (void)fi;
    if (rc >= 0)
        fprintf(stderr, "read %d bytes from %s at offset %lld\n", rc, path, (long long)off);
    return rc;
}

static int x_write(const char *path, const char *buf, size_t size, off_t off,
                   struct fuse_file_info *fi)
{
    int rc = fs_done(op_write(path, buf, size, off));

    (void)fi;
    if (rc >= 0)
        fprintf(stderr, "write %d bytes to %s at offset %lld\n", rc, path, (long long)off);
    else
        report(rc, "write to", path);
    return rc;
}

static int x_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    (void)fi;
    return report(fs_done(op_create(path, mode, caller_uid(), caller_gid())), "create file", path);
}

static int x_mkdir(const char *path, mode_t mode)
{
    return report(fs_done(op_mkdir(path, mode, caller_uid(), caller_gid())), "create directory", path);
}

static int x_unlink(const char *path) { return report(fs_done(op_unlink(path)), "remove file", path); }
static int x_rmdir(const char *path) { return report(fs_done(op_rmdir(path)), "remove directory", path); }

static int x_link(const char *from, const char *to)
{
    fprintf(stderr, "hard link %s -> %s\n", to, from);
    return report(fs_done(op_link(from, to)), "hard link", to);
}

static int x_rename(const char *from, const char *to, unsigned int flags)
{
    if (flags)
        return -EINVAL;
    fprintf(stderr, "rename %s -> %s\n", from, to);
    return report(fs_done(op_rename(from, to)), "rename", from);
}

static int x_symlink(const char *target, const char *path)
{
    fprintf(stderr, "symlink %s -> %s\n", path, target);
    return report(fs_done(op_symlink(target, path, caller_uid(), caller_gid())), "symlink", path);
}

static int x_readlink(const char *path, char *buf, size_t size)
{
    return report(op_readlink(path, buf, size), "read link", path);
}

static int x_truncate(const char *path, off_t size, struct fuse_file_info *fi)
{
    (void)fi;
    fprintf(stderr, "truncate %s to %lld bytes\n", path, (long long)size);
    return report(fs_done(op_truncate(path, size)), "truncate", path);
}

static int x_chmod(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    (void)fi;
    fprintf(stderr, "chmod %s to %o\n", path, (unsigned)(mode & 07777));
    return report(fs_done(op_chmod(path, mode)), "chmod", path);
}

static int x_chown(const char *path, uid_t uid, gid_t gid, struct fuse_file_info *fi)
{
    (void)fi;
    return report(fs_done(op_chown(path, uid, gid)), "change owner of", path);
}

static int x_utimens(const char *path, const struct timespec ts[2], struct fuse_file_info *fi)
{
    (void)fi;
    return report(fs_done(op_utimens(path, ts)), "set times of", path);
}

static int x_statfs(const char *path, struct statvfs *st)
{
    (void)path;
    memset(st, 0, sizeof(*st));
    st->f_bsize = BS;
    st->f_frsize = BS;
    st->f_blocks = r32(F.sb, 4);
    st->f_bfree = r32(F.sb, 12);
    st->f_bavail = r32(F.sb, 12);
    st->f_files = r32(F.sb, 0);
    st->f_ffree = r32(F.sb, 16);
    st->f_namemax = 255;
    return 0;
}

static void *x_init(struct fuse_conn_info *conn, struct fuse_config *cfg)
{
    (void)conn;
    cfg->use_ino = 1;
    return NULL;
}

static void x_destroy(void *data)
{
    (void)data;
    fs_close();
}

static const struct fuse_operations ops = {
    .getattr = x_getattr,
    .readdir = x_readdir,
    .open = x_open,
    .read = x_read,
    .write = x_write,
    .create = x_create,
    .mkdir = x_mkdir,
    .unlink = x_unlink,
    .rmdir = x_rmdir,
    .rename = x_rename,
    .link = x_link,
    .symlink = x_symlink,
    .readlink = x_readlink,
    .truncate = x_truncate,
    .chmod = x_chmod,
    .chown = x_chown,
    .utimens = x_utimens,
    .statfs = x_statfs,
    .init = x_init,
    .destroy = x_destroy,
};

/* ext4fuse IMAGE MOUNTPOINT [FUSE options] */
int main(int argc, char *argv[])
{
    char *args[64];
    int n = 0;

    if (argc < 3 || argc > 60) {
        fprintf(stderr, "usage: %s IMAGE MOUNTPOINT [FUSE options]\n", argv[0]);
        return 2;
    }
    if (fs_open(argv[1]) < 0) {
        fprintf(stderr, "cannot mount %s\n", argv[1]);
        return 1;
    }
    /* FUSE gets everything except the image, plus single-threaded and permission checks. */
    args[n++] = argv[0];
    for (int i = 2; i < argc; i++)
        args[n++] = argv[i];
    args[n++] = "-s";
    args[n++] = "-o";
    args[n++] = "default_permissions";
    return fuse_main(n, args, &ops, NULL);
}
