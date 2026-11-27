#define FUSE_USE_VERSION 31
#include <fuse.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static const char *msg = "hello from user space\n";

static void *hello_init(struct fuse_conn_info *conn, struct fuse_config *cfg)
{
    (void)conn;
    cfg->attr_timeout = 0;      /* no kernel caching: easier to debug */
    cfg->entry_timeout = 0;
    cfg->negative_timeout = 0;
    return NULL;
}

static int hello_getattr(const char *path, struct stat *st,
                         struct fuse_file_info *fi)
{
    (void)fi;
    fprintf(stderr, "[hello] getattr %s\n", path);
    memset(st, 0, sizeof *st);
    if (strcmp(path, "/") == 0) {
        st->st_mode = S_IFDIR | 0755;
        st->st_nlink = 2;
        return 0;
    }
    if (strcmp(path, "/hello.txt") == 0) {
        st->st_mode = S_IFREG | 0444;
        st->st_nlink = 1;
        st->st_size = (off_t)strlen(msg);
        return 0;
    }
    return -ENOENT;
}

static int hello_readdir(const char *path, void *buf, fuse_fill_dir_t fill,
                         off_t off, struct fuse_file_info *fi,
                         enum fuse_readdir_flags flags)
{
    (void)off; (void)fi; (void)flags;
    fprintf(stderr, "[hello] readdir %s\n", path);
    if (strcmp(path, "/") != 0)
        return -ENOENT;
    fill(buf, ".", NULL, 0, 0);
    fill(buf, "..", NULL, 0, 0);
    fill(buf, "hello.txt", NULL, 0, 0);
    return 0;
}

static int hello_open(const char *path, struct fuse_file_info *fi)
{
    if (strcmp(path, "/hello.txt") != 0)
        return -ENOENT;
    if ((fi->flags & O_ACCMODE) != O_RDONLY)
        return -EACCES;
    return 0;
}

static int hello_read(const char *path, char *buf, size_t size, off_t off,
                      struct fuse_file_info *fi)
{
    (void)fi;
    fprintf(stderr, "[hello] read %s size=%zu off=%lld\n", path, size, (long long)off);
    size_t len = strlen(msg);
    if ((size_t)off >= len)
        return 0;
    if (off + size > len)
        size = len - (size_t)off;
    memcpy(buf, msg + off, size);
    return (int)size;
}

static const struct fuse_operations hello_ops = {
    .init    = hello_init,
    .getattr = hello_getattr,
    .readdir = hello_readdir,
    .open    = hello_open,
    .read    = hello_read,
};

int main(int argc, char *argv[])
{
    return fuse_main(argc, argv, &hello_ops, NULL);
}
