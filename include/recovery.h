#ifndef EXT4FUSE_RECOVERY_H
#define EXT4FUSE_RECOVERY_H

#include "common.h"

/*
 * Journal recovery (presentation 2.5, "Recovery reads the log three times").
 *
 * PASS_SCAN   from s_start, follow descriptor and commit blocks with the expected
 *             sequence numbers; stop at the first invalid block. The result is the
 *             last complete transaction.
 * PASS_REVOKE collect the revoke records of the complete transactions
 *             (block -> highest sequence number that revoked it).
 * PASS_REPLAY for every tag of every complete transaction, in log order, write the
 *             logged copy to its home block unless a revoke of this or a later
 *             transaction covers it. Then the log is marked empty (s_start = 0).
 *
 * Replay writes whole block images to fixed places, so it is idempotent: a crash
 * during recovery is followed by the same recovery again.
 *
 * map/count: the journal block map (jmap) built by the mount sequence.
 * replayed: output, number of complete transactions that were replayed.
 * Returns 0 or a negative errno.
 */
int jnl_recover(struct fs *fs, const uint64_t *map, uint32_t count, uint32_t *replayed);

#endif
