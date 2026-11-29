#include "fuse_ops.h"
#include "common.h"
#include "log.h"

#include <string.h>
#include <sys/stat.h>

static void *ext4_init(struct fuse_conn_info *conn, struct fuse_config *cfg)
{
    (void)conn;
    LOG_DEBUG("init");

    cfg->use_ino = 1;
    cfg->attr_timeout = 0;
    cfg->entry_timeout = 0;
    cfg->negative_timeout = 0;
    cfg->direct_io = 1;

    LOG_DEBUG("init -> NULL");
    return NULL;
}

static int ext4_getattr(const char *path, struct stat *st, struct fuse_file_info *fi)
{
    (void)fi;
    LOG_DEBUG("getattr path=%s", path);

    memset(st, 0, sizeof(*st));

    if (strcmp(path, "/") == 0) {
        st->st_mode = S_IFDIR | 0755;
        st->st_nlink = 2;
        LOG_DEBUG("getattr path=%s -> 0", path);
        return 0;
    }

    LOG_DEBUG("getattr path=%s -> %d", path, -ENOENT);
    return -ENOENT;
}

static int ext4_readdir(const char *path, void *buf, fuse_fill_dir_t filler, off_t off,
                        struct fuse_file_info *fi, enum fuse_readdir_flags flags)
{
    (void)off;
    (void)fi;
    (void)flags;
    LOG_DEBUG("readdir path=%s", path);

    if (strcmp(path, "/") != 0) {
        LOG_DEBUG("readdir path=%s -> %d", path, -ENOENT);
        return -ENOENT;
    }

    if (filler(buf, ".", NULL, 0, 0) != 0) {
        LOG_DEBUG("readdir path=%s -> %d", path, -ENOMEM);
        return -ENOMEM;
    }

    if (filler(buf, "..", NULL, 0, 0) != 0) {
        LOG_DEBUG("readdir path=%s -> %d", path, -ENOMEM);
        return -ENOMEM;
    }

    LOG_DEBUG("readdir path=%s -> 0", path);
    return 0;
}

static const struct fuse_operations ops = {
    .init = ext4_init,
    .getattr = ext4_getattr,
    .readdir = ext4_readdir,
};

const struct fuse_operations *ext4_fuse_ops(void)
{
    return &ops;
}
