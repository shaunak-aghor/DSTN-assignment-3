#ifndef JOURNAL_H
#define JOURNAL_H

// metadata transactions, jbd2 commit/checkpoint and recovery

#include "ext4.h"

int mread(uint32_t blk, void *buf);
int mwrite(uint32_t blk, const void *buf);
int jnl_open(void);
int fs_done(int rc);

#endif
