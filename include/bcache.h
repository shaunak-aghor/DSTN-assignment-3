#ifndef EXT4FUSE_BCACHE_H
#define EXT4FUSE_BCACHE_H

#include "common.h"

// Metadata block access with a journal

/* One block copy: its home block number and fs->block_size bytes. */
struct bc_entry {
    uint64_t blk;
    uint8_t *data;
};

// a list of block copies, searched linearly (lists stay small
struct bc_list {
    struct bc_entry *items;
    uint32_t count;
    uint32_t capacity;
};

/* Find blk in list; returns its entry or NULL. */
struct bc_entry *bc_list_find(struct bc_list *list, uint64_t blk);

// store a copy of data (block_size bytes) for blk in list
int bc_list_put(struct bc_list *list, uint64_t blk, const uint8_t *data, uint32_t block_size);

/* Free every copy and empty the list. */
void bc_list_clear(struct bc_list *list);

// Read metadata block blk into buf
int bc_read(struct fs *fs, uint64_t blk, void *buf);

// Write metadata block blk
int bc_write(struct fs *fs, uint64_t blk, const void *buf);

#endif
