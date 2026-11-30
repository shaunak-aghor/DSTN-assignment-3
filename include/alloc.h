#ifndef EXT4FUSE_ALLOC_H
#define EXT4FUSE_ALLOC_H

#include "common.h"

/* inode and block allocation */

/* Allocate an inode */
int ialloc(struct fs *fs, uint32_t parent, bool is_dir, uint32_t *ino);

/* Release inode ino: clear its bitmap bit, increase the free counts */
int ifree(struct fs *fs, uint32_t ino, bool is_dir);

/* allocate up to want contiguous blocks near goal */
int balloc(struct fs *fs, uint64_t goal, uint32_t want, uint64_t *start, uint32_t *got);

/* release len blocks starting at start */
int bfree(struct fs *fs, uint64_t start, uint32_t len);

#endif
