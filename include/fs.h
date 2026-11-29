#ifndef EXT4FUSE_FS_H
#define EXT4FUSE_FS_H

#include "blockdev.h"
#include "common.h"
#include "ext4_disk.h"

/*
 * In-memory mount state for an ext4 filesystem instance.
 * Passed as the first argument to all metadata, allocation, file, dir, and path calls.
 */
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
};

#endif
