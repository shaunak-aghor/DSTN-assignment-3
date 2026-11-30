#ifndef OPS_H
#define OPS_H

/* File system operations used by the FUSE callbacks. */

#include "ext4.h"

int op_getattr(const char *path, struct stat *st);
int op_read(const char *path, char *buf, size_t size, off_t off);
int op_write(const char *path, const char *buf, size_t size, off_t off);
int op_truncate(const char *path, off_t size);
int op_create(const char *path, mode_t mode, uid_t uid, gid_t gid);
int op_mkdir(const char *path, mode_t mode, uid_t uid, gid_t gid);
int op_unlink(const char *path);
int op_rmdir(const char *path);
int op_rename(const char *from, const char *to);
int op_link(const char *from, const char *to);
int op_symlink(const char *target, const char *path, uid_t uid, gid_t gid);
int op_readlink(const char *path, char *buf, size_t size);
int op_chmod(const char *path, mode_t mode);
int op_chown(const char *path, uid_t uid, gid_t gid);
int op_utimens(const char *path, const struct timespec ts[2]);

#endif
