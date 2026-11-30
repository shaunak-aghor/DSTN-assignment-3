#ifndef EXT4FUSE_FS_H
#define EXT4FUSE_FS_H

#include "blockdev.h"
#include "common.h"
#include "ext4_disk.h"
#include "journal.h"

// In-memory mount state for an ext4 filesystem instance
// An inode that is open, and how many open files refer to it (orphan list, 2.5).
struct open_inode {
    uint32_t ino;
    uint32_t count;
};

struct fs {
    struct blockdev dev;
    struct ext4_super_block sb;
    struct ext4_group_desc *gd;
    uint32_t block_size;
    uint32_t inode_size;
    uint32_t n_groups;
    uint32_t fs_seed;
    bool readonly;
    bool has_csum;
    struct journal jnl;
    struct open_inode *open_inodes;
    uint32_t open_count;
    uint32_t open_capacity;
};

// Mount sequence: open the image
int fs_mount(struct fs *fs, const char *image_path, bool readonly);

// Release everything fs_mount set up: the group descirptors and the image file.
void fs_unmount(struct fs *fs);

#endif
