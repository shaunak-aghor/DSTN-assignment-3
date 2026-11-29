#ifndef EXT4FUSE_ALLOC_H
#define EXT4FUSE_ALLOC_H

#include "common.h"

/*
 * Inode and block allocation (presentation 1.2). Every allocation and release
 * updates free space in all three places: the bitmap, the group descriptor
 * and the superblock ("Free space is recorded in three places").
 */

/*
 * Allocate an inode (presentation 1.2, "Inode allocation").
 * Files go to the parent's group first, then the next groups. Directories go to a
 * group with at least the average number of free inodes and few directories.
 * The new inode is written as all zeros; the caller fills it.
 *
 * fs:     mounted, writable filesystem.
 * parent: inode number of the parent directory.
 * is_dir: true when the new inode will be a directory.
 * ino:    output: the new inode number.
 *
 * Returns 0, -ENOSPC if no group has a free inode, or another negative errno.
 */
int ialloc(struct fs *fs, uint32_t parent, bool is_dir, uint32_t *ino);

/*
 * Release inode ino: clear its bitmap bit, increase the free counts, decrease the
 * directory count for a directory, and set i_dtime (presentation 1.2).
 * Returns 0 or a negative errno.
 */
int ifree(struct fs *fs, uint32_t ino, bool is_dir);

/*
 * Allocate up to want contiguous blocks near goal (presentation 1.2, "Block
 * allocation: contiguity through a goal block"). Search order:
 *   1. a free run of the full length that starts exactly at goal;
 *   2. the first free run of the full length after goal (same group, then next groups);
 *   3. the longest free run found (shorter; the caller asks again for the rest).
 * A run never crosses a group boundary.
 *
 * fs:    mounted, writable filesystem.
 * goal:  preferred first block (a hint); 0 means "no preference".
 * want:  number of blocks wanted (1 or more).
 * start: output: first allocated block.
 * got:   output: number of allocated blocks (1 <= got <= want).
 *
 * Returns 0, -ENOSPC if no block is free, or another negative errno.
 */
int balloc(struct fs *fs, uint64_t goal, uint32_t want, uint64_t *start, uint32_t *got);

/*
 * Release len blocks starting at start. The range may cross group boundaries.
 * Returns 0, -EINVAL if a block is outside the data area or already free, or
 * another negative errno.
 */
int bfree(struct fs *fs, uint64_t start, uint32_t len);

#endif
