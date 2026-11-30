#ifndef EXT4FUSE_BACKUP_H
#define EXT4FUSE_BACKUP_H

#include "common.h"

/*
 * Save a bitmap-guided backup of the mounted filesystem fs to out_path.
 * Only blocks marked as used in the block bitmaps (with BLOCK_UNINIT groups
 * synthesized in memory) are written, grouped into contiguous runs, followed
 * by a whole-file CRC32C checksum. Refuses if the journal is not empty.
 *
 * fs:       mounted filesystem state (typically mounted read-only).
 * out_path: destination backup file path.
 *
 * Returns 0 on success or a negative errno (-EBUSY, -EIO, -errno) on failure.
 */
int backup_save(struct fs *fs, const char *out_path);

/*
 * Restore a bitmap-guided backup from backup_path into image_path.
 * Verifies the whole-file checksum before modifying image_path, creates a
 * zero-filled image of blocks_count * block_size bytes, writes each run back
 * to its original block numbers, and verifies the restored superblock UUID.
 *
 * backup_path: path to the backup file created by backup_save().
 * image_path:  destination ext4 image path to create or overwrite.
 *
 * Returns 0 on success or a negative errno (-EIO, -EINVAL, -errno) on failure.
 */
int backup_restore(const char *backup_path, const char *image_path);

#endif
