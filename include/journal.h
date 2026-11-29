#ifndef EXT4FUSE_JOURNAL_H
#define EXT4FUSE_JOURNAL_H

#include "bcache.h"
#include "common.h"
#include "ext4_disk.h"
#include "jbd2_disk.h"

/*
 * The JBD2 journal (presentation 2.3 and 2.4): synchronous, one operation per
 * transaction, ordered mode, quarantine of freed blocks instead of revoke records.
 */

/* Journal features we understand: revoke records, 64-bit numbers, CSUM_V3 checksums. */
#define JNL_KNOWN_INCOMPAT (JBD2_FEATURE_INCOMPAT_REVOKE | JBD2_FEATURE_INCOMPAT_64BIT | \
                            JBD2_FEATURE_INCOMPAT_CSUM_V3)

/* A range of blocks freed by a transaction that is not checkpointed yet. */
struct quarantine_range {
    uint64_t start;
    uint32_t len;
};

struct journal {
    bool loaded;                 /* the image has a journal and it is in use */
    uint32_t maxlen;             /* blocks in the journal (s_maxlen) */
    uint32_t first;              /* first log block (s_first) */
    uint32_t head;               /* next free log block */
    uint32_t next_tid;           /* sequence number of the next transaction */
    uint32_t csum_seed;          /* crc32c(~0, journal UUID), for CSUM_V3 */
    uint64_t *map;               /* journal block j -> disk block (jmap) */
    journal_superblock_t jsb;    /* journal superblock (big-endian fields) */

    bool in_tx;                  /* a transaction is running */
    bool failed;                 /* a log write failed: no more commits (see jnl_begin) */
    struct bc_list tx;           /* metadata blocks of the running transaction */
    struct bc_list checkpoint;   /* committed blocks that are not home yet */

    /* Copies for jnl_abort: the in-memory superblock and descriptors at jnl_begin. */
    struct ext4_super_block saved_sb;
    struct ext4_group_desc *saved_gd;

    /* Blocks freed since the last checkpoint; the allocator does not reuse them. */
    struct quarantine_range *quarantine;
    uint32_t quarantine_count;
    uint32_t quarantine_capacity;
    uint32_t tx_quarantine_start; /* ranges from here on belong to the open transaction */

    /* Testing: checkpoint after every commit (presentation 2.4, "eager mode"). */
    bool eager_checkpoint;

    /* Testing: crash (exit without cleanup) at a named point (EXT4FUSE_CRASH_AT). */
    char crash_at[32];
    uint32_t crash_count;        /* crash the n-th time the point is reached */
    uint32_t crash_hits;
};

/*
 * Start using the journal of a mounted file system (mount sequence, 2.5).
 * map: disk block of each journal block 0 .. count-1 (bmap of inode 8), computed
 * by the caller; the journal keeps the array and frees it in jnl_unload.
 * The journal must be empty (s_start = 0); replay is done before this.
 * Returns 0, or -EIO for a bad journal superblock, or -ENOTSUP for a feature we
 * do not know.
 */
int jnl_load(struct fs *fs, uint64_t *map, uint32_t count);

/*
 * Checkpoint everything and release the journal state (clean unmount).
 * Returns 0 or a negative errno.
 */
int jnl_unload(struct fs *fs);

/*
 * Start a transaction (tx_begin). Without a loaded journal this does nothing and
 * returns 0. Returns -ENOMEM if the rollback copies cannot be made, and -EROFS after
 * a failed log write (like JBD2's journal abort): the log on disk is then left as it
 * is and s_start is never cleared, so the next mount must replay it before use
 * (jnl_recover, issue #38; until then the mount refuses it). A caller that gets an
 * error must not change anything.
 */
int jnl_begin(struct fs *fs);

/*
 * Commit the running transaction (presentation 2.3, "Commit in pseudocode"):
 * flush the data, write a descriptor and the escaped copies, flush, write the commit
 * block, flush. The copies move to the checkpoint list. Checkpoints first when the
 * log has no room. Returns 0 or a negative errno. If a write to the log fails, the
 * journal is marked failed (see jnl_begin). A failed eager checkpoint is only
 * logged: the operation itself is committed, and the blocks stay for the next one.
 */
int jnl_commit(struct fs *fs);

/*
 * Drop the running transaction: its staged metadata never reaches the disk, the
 * in-memory superblock and group descriptors return to their state at jnl_begin,
 * and its quarantine ranges are dropped. File data is not staged (ordered mode), so
 * data blocks that were already written stay written; only metadata is undone.
 */
void jnl_abort(struct fs *fs);

/*
 * Checkpoint (presentation 2.4): write every committed block home, flush, mark the
 * log empty (s_start = 0), flush, empty the quarantine. Ranges freed by a transaction
 * that is still open stay quarantined: its copies are not home yet. Returns 0 or a
 * negative errno; -EIO after the journal failed.
 */
int jnl_checkpoint(struct fs *fs);

/* Remember that blocks [start, start + len) were freed (quarantine, 2.3). */
int jnl_quarantine_add(struct fs *fs, uint64_t start, uint32_t len);

/* True if blk was freed since the last checkpoint and must not be reused yet. */
bool jnl_is_quarantined(const struct fs *fs, uint64_t blk);

/*
 * True if committed transactions freed blocks that a checkpoint would release.
 * The allocator checkpoints and tries again when such blocks make the disk look full.
 */
bool jnl_has_committed_quarantine(const struct fs *fs);

/* True if the CRC32C in the journal superblock matches (CSUM_V3, 2.3). */
bool jnl_jsb_checksum_ok(const journal_superblock_t *jsb);

/*
 * Crash test hook (issue #40): if EXT4FUSE_CRASH_AT names this point, the process
 * exits immediately (no flush, no unmount) the EXT4FUSE_CRASH_COUNT-th time
 * (default 1) the point is reached. Points: data, descriptor, commit,
 * checkpoint_home, checkpoint_jsb, after_checkpoint.
 */
void jnl_crash_point(struct fs *fs, const char *point);

/* Number of journal blocks a transaction of n metadata blocks needs. */
uint32_t jnl_blocks_needed(const struct fs *fs, uint32_t n);

#endif
