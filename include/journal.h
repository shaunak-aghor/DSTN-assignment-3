#ifndef EXT4FUSE_JOURNAL_H
#define EXT4FUSE_JOURNAL_H

#include "bcache.h"
#include "common.h"
#include "ext4_disk.h"
#include "jbd2_disk.h"

// The JBD2 journal: synchronous, one operation per transction, ordered mode

// Journal features we understand: revoke records, 64-bit numbers, CSUM_V3 cheksums.
#define JNL_KNOWN_INCOMPAT (JBD2_FEATURE_INCOMPAT_REVOKE | JBD2_FEATURE_INCOMPAT_64BIT | \
                            JBD2_FEATURE_INCOMPAT_CSUM_V3)

/* A range of blocks freed by a transaction that is not checkpointed yet. */
struct quarantine_range {
    uint64_t start;
    uint32_t len;
};

struct journal {
    bool loaded;                 // the image has a journal and it is in use
    uint32_t maxlen;             /* blocks in the journal (s_maxlen) */
    uint32_t first;              // first log block (s_first)
    uint32_t head;               /* next free log block */
    uint32_t next_tid;           // sequence number of the next transaction
    uint32_t csum_seed;          /* crc32c(~0, journal UUID), for CSUM_V3 */
    uint64_t *map;               // journal block j -> disk block (jmap)
    journal_superblock_t jsb;    /* journal superblock (big-endian fields) */

    bool in_tx;                  // a transaction is running
    bool failed;                 /* a log write failed: no more commits (see jnl_begin) */
    struct bc_list tx;           // metadata blocks of the running transaction
    struct bc_list checkpoint;   /* committed blocks that are not home yet */

    // Copies for jnl_abort: the in-memory superblock and descriptors at jnl_begin.
    struct ext4_super_block saved_sb;
    struct ext4_group_desc *saved_gd;

    /* Blocks freed since the last checkpoint; the allocator does not reuse them. */
    struct quarantine_range *quarantine;
    uint32_t quarantine_count;
    uint32_t quarantine_capacity;
    uint32_t tx_quarantine_start; // ranges from here on belong to the open transaction

    /* Testing: checkpoint after every commit. */
    bool eager_checkpoint;
};

// Start using the journal of a mounted file system
int jnl_load(struct fs *fs, uint64_t *map, uint32_t count);

// checkpoint everything and release the journal state (clean unmount)
int jnl_unload(struct fs *fs);

// start a transaction (tx_begin)
int jnl_begin(struct fs *fs);

// Commit the running transaction
int jnl_commit(struct fs *fs);

// drop the running transaction
void jnl_abort(struct fs *fs);

// Checkpoint: write every committed block home, flush
int jnl_checkpoint(struct fs *fs);

// Remember that blocks [start, start + len) were freed.
int jnl_quarantine_add(struct fs *fs, uint64_t start, uint32_t len);

/* True if blk was freed since the last checkpoint and must not be reused yet. */
bool jnl_is_quarantined(const struct fs *fs, uint64_t blk);

// True if committed transactions freed blocks that a checkpoint would release
bool jnl_has_committed_quarantine(const struct fs *fs);

/* True if the CRC32C in the journal superblock matches. */
bool jnl_jsb_checksum_ok(const journal_superblock_t *jsb);

// Number of journal blocks a transaction of n metadata blocks needs.
uint32_t jnl_blocks_needed(const struct fs *fs, uint32_t n);

#endif
