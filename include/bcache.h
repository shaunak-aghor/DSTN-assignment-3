#ifndef EXT4FUSE_BCACHE_H
#define EXT4FUSE_BCACHE_H

#include "common.h"

/*
 * Metadata block access with a journal (presentation 2.3, "The transaction
 * interface used by all operations", and 2.4, "The life of a metadata block").
 *
 * The layers above read and write metadata blocks only through bc_read and
 * bc_write. While a transaction runs, bc_write keeps a copy of the block in the
 * transaction instead of writing it home. After the commit, the copy moves to the
 * checkpoint list and stays there until the checkpoint writes it home. bc_read
 * always returns the newest version: transaction, then checkpoint list, then disk.
 *
 * File data does not use this: it is written home directly (ordered mode).
 */

/* One block copy: its home block number and fs->block_size bytes. */
struct bc_entry {
    uint64_t blk;
    uint8_t *data;
};

/* A list of block copies, searched linearly (lists stay small: one transaction,
 * or at most the size of the journal). */
struct bc_list {
    struct bc_entry *items;
    uint32_t count;
    uint32_t capacity;
};

/* Find blk in list; returns its entry or NULL. */
struct bc_entry *bc_list_find(struct bc_list *list, uint64_t blk);

/*
 * Store a copy of data (block_size bytes) for blk in list; an existing copy of the
 * same block is replaced ("last version wins"). Returns 0 or -ENOMEM.
 */
int bc_list_put(struct bc_list *list, uint64_t blk, const uint8_t *data, uint32_t block_size);

/* Free every copy and empty the list. */
void bc_list_clear(struct bc_list *list);

/*
 * Read metadata block blk into buf: the copy of the running transaction if there is
 * one, else the copy waiting for the checkpoint, else the block on disk.
 * Returns 0 or a negative errno.
 */
int bc_read(struct fs *fs, uint64_t blk, void *buf);

/*
 * Write metadata block blk. During a transaction the copy is kept in the transaction
 * (logged at commit); without a transaction it is written home directly, and an older
 * copy in the checkpoint list is replaced so reads stay consistent.
 * Returns 0 or a negative errno.
 */
int bc_write(struct fs *fs, uint64_t blk, const void *buf);

#endif
