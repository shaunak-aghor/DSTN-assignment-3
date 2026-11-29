#ifndef EXT4FUSE_FUSE_OPS_H
#define EXT4FUSE_FUSE_OPS_H

#define FUSE_USE_VERSION 31
#include <fuse.h>

/* Return the FUSE operations table for ext4fuse. */
const struct fuse_operations *ext4_fuse_ops(void);

#endif
