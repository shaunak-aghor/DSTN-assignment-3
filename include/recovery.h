#ifndef EXT4FUSE_RECOVERY_H
#define EXT4FUSE_RECOVERY_H

#include "common.h"

/* Journal recovery */
int jnl_recover(struct fs *fs, const uint64_t *map, uint32_t count, uint32_t *replayed);

#endif
