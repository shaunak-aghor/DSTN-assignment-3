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

/*
 * Mount sequence (presentation 2.5): open the image, read and validate the
 * superblock (restoring it from a verified backup when needed), and load and
 * verify the group descriptors.
 * Journal recovery and orphan cleanup are added in milestone M4; until then an
 * image whose journal needs recovery is refused.
 *
 * fs:         state to fill; zeroed by this function.
 * image_path: path of the ext4 image file.
 * readonly:   true to open the image read-only.
 *
 * Returns 0 on success or a negative errno; on failure nothing stays open.
 */
int fs_mount(struct fs *fs, const char *image_path, bool readonly);

/*
 * Release everything fs_mount set up: the group descriptors and the image file.
 * fs: mounted filesystem state.
 */
void fs_unmount(struct fs *fs);

#endif
