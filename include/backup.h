#ifndef EXT4FUSE_BACKUP_H
#define EXT4FUSE_BACKUP_H

#include "common.h"

/* save a bitmap-guided backup of the mounted filesystem fs to out_path */
int backup_save(struct fs *fs, const char *out_path);

/* Restore a bitmap-guided backup from backup_path into image_path */
int backup_restore(const char *backup_path, const char *image_path);

#endif
