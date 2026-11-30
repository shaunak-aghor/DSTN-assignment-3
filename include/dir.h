#ifndef EXT4FUSE_DIR_H
#define EXT4FUSE_DIR_H

#include "common.h"
#include "ext4_disk.h"

/* callback invoked by dir_iterate() for each active entry in a directry */
typedef int (*dir_iter_cb)(uint32_t ino, uint8_t file_type, const char *name,
                           size_t name_len, void *arg);

/* iterate over all active entires in directory dir_ino */
int dir_iterate(struct fs *fs, uint32_t dir_ino, dir_iter_cb cb, void *arg);

/* Look up name in directory dir_ino and store its inode number in *out_ino */
int dir_lookup(struct fs *fs, uint32_t dir_ino, const char *name, uint32_t *out_ino);

/* Longest entry name: name_len is one byte. */
#define DIR_NAME_MAX 255u

/* Directory entry type (EXT4_FT_*) for an inode mode (S_IFREG, S_IFDIR, ...). */
uint8_t dir_file_type(uint16_t mode);

/* add the entry (name -> ino) to directory dir_ino */
int dir_add(struct fs *fs, uint32_t dir_ino, const char *name, uint32_t ino,
            uint8_t file_type);

/* remove the entry name from directory dir_ino */
int dir_remove(struct fs *fs, uint32_t dir_ino, const char *name, uint32_t *removed_ino);

/* Give a new, empty directory its first block with "." (dir_ino) and ".." (parent_ino) */
int dir_init(struct fs *fs, uint32_t dir_ino, struct ext4_inode *dir, uint32_t parent_ino);

/* return 1 if directory dir_ino contains only "." and ".." */
int dir_is_empty(struct fs *fs, uint32_t dir_ino);

/* point the ".." entry of directory dir_ino to new_parent */
int dir_set_dotdot(struct fs *fs, uint32_t dir_ino, uint32_t new_parent);

#endif
