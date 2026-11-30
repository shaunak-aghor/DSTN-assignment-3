#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "disk.h"
#include "journal.h"

#define JMAGIC 0xC03B3998u

/* Disk block of journal block j. */
static uint32_t jblk(uint32_t j)
{
    return bmap(F.jinode, j);
}

/* Read a metadata block: the running transaction's copy if it has one, else the disk. */
int mread(uint32_t blk, void *buf)
{
    for (int i = 0; i < F.ntx; i++) {
        if (F.txblk[i] == blk) {
            memcpy(buf, F.txdata[i], BS);
            return 0;
        }
    }
    return bread(blk, buf);
}

/* Write a metadata block into the running transaction. */
int mwrite(uint32_t blk, const void *buf)
{
    int i = 0;

    while (i < F.ntx && F.txblk[i] != blk)
        i++;
    if (i == MAX_TX)
        return -ENOSPC;
    if (i == F.ntx) {
        F.txdata[i] = malloc(BS);
        F.txblk[i] = blk;
        F.ntx++;
    }
    memcpy(F.txdata[i], buf, BS);
    return 0;
}

static void clear_tx(void)
{
    for (int i = 0; i < F.ntx; i++)
        free(F.txdata[i]);
    F.ntx = 0;
}

/* Write the journal superblock with its checksum, then flush. */
static void jsb_write(void)
{
    wb32(F.jsb, 0xFC, 0);
    wb32(F.jsb, 0xFC, crc32c(~0u, F.jsb, 1024));
    bwrite(jblk(0), F.jsb);
    fsync(F.fd);
}

static void header(uint8_t *blk, uint32_t type)
{
    memset(blk, 0, BS);
    wb32(blk, 0, JMAGIC);
    wb32(blk, 4, type);
    wb32(blk, 8, F.tid);
}

/* If the log holds a committed transaction, copy its blocks home. Returns 1 if replayed. */
static int recover(void)
{
    uint8_t desc[BS], buf[BS];
    uint32_t homes[MAX_TX];
    uint32_t start = rb32(F.jsb, 28), seq = rb32(F.jsb, 24);
    uint32_t n = 0, off = 12, flags = 0;
    int done = 0;

    if (start == 0) {
        fprintf(stderr, "journal: log is empty, nothing to replay\n");
        return 0;
    }
    fprintf(stderr, "journal: log is not empty (starts at block %u), recovering\n", start);
    bread(jblk(start), desc);
    if (rb32(desc, 0) == JMAGIC && rb32(desc, 4) == 1 && rb32(desc, 8) == seq) {
        /* Step 1: the tags of the descriptor. */
        while (!(flags & 8) && n < MAX_TX) {
            homes[n] = rb32(desc, off);
            flags = rb32(desc, off + 4);
            off += (flags & 2) ? 16 : 32;
            n++;
        }
        /* Step 2: replay only if the commit block is there. */
        bread(jblk(start + 1 + n), buf);
        if (rb32(buf, 0) == JMAGIC && rb32(buf, 4) == 2 && rb32(buf, 8) == seq) {
            for (uint32_t i = 0; i < n; i++) {
                bread(jblk(start + 1 + i), buf);
                bwrite(homes[i], buf);
            }
            fsync(F.fd);
            done = 1;
            fprintf(stderr, "journal: replayed transaction %u (%u blocks)\n", seq, n);
        }
    }
    if (!done)
        fprintf(stderr, "journal: last transaction has no commit block, ignored\n");
    wb32(F.jsb, 28, 0);
    wb32(F.jsb, 24, seq + 1);
    jsb_write();
    return done;
}

/* Load the journal (inode 8), replay it if needed, and switch it to CSUM_V3. */
int jnl_open(void)
{
    iread(JOURNAL_INO, F.jinode);
    bread(jblk(0), F.jsb);
    if (rb32(F.jsb, 0) != JMAGIC) {
        fprintf(stderr, "journal: bad magic number\n");
        return -EIO;
    }
    fprintf(stderr, "journal: magic 0xC03B3998 found, %u blocks\n", rb32(F.jsb, 16));
    F.jfirst = rb32(F.jsb, 20);
    F.jseed = crc32c(~0u, F.jsb + 48, 16);
    if (recover())
        reload_meta();
    wb32(F.jsb, 36, rb32(F.jsb, 36) & ~1u);
    wb32(F.jsb, 40, (rb32(F.jsb, 40) & ~8u) | 0x10);
    F.jsb[0x50] = 4;
    jsb_write();
    F.tid = rb32(F.jsb, 24);
    return 0;
}

/* Commit the transaction to the log, then write it home and empty the log again. */
static int commit(void)
{
    uint8_t blk0[BS], desc[BS], cblk[BS];
    uint32_t pos = F.jfirst, off = 12, seq = __builtin_bswap32(F.tid);
    int n;

    if (F.ntx == 0)
        return 0;
    for (uint32_t g = 0; g < F.groups; g++)
        gd_csum(g);
    mwrite(1, F.gdt);
    sb_csum();
    mread(0, blk0);
    memcpy(blk0 + 1024, F.sb, 1024);
    mwrite(0, blk0);
    n = F.ntx;

    /* Step 1: file data is on disk, and the log start is recorded. */
    fsync(F.fd);
    wb32(F.jsb, 28, pos);
    wb32(F.jsb, 24, F.tid);
    jsb_write();

    /* Step 2: descriptor block and copies of the metadata blocks. */
    header(desc, 1);
    for (int i = 0; i < n; i++) {
        uint32_t crc = crc32c(crc32c(F.jseed, &seq, 4), F.txdata[i], BS);
        wb32(desc, off, F.txblk[i]);
        wb32(desc, off + 4, (i ? 2 : 0) | (i == n - 1 ? 8 : 0));
        wb32(desc, off + 12, crc);
        off += 16;
        if (i == 0) {
            memcpy(desc + off, F.jsb + 48, 16);
            off += 16;
        }
        bwrite(jblk(pos + 1 + i), F.txdata[i]);
    }
    wb32(desc, BS - 4, crc32c(F.jseed, desc, BS));
    bwrite(jblk(pos), desc);
    fsync(F.fd);

    /* Step 3: the commit block makes the transaction durable. */
    header(cblk, 2);
    wb32(cblk, 0x34, (uint32_t)time(NULL));
    wb32(cblk, 16, crc32c(F.jseed, cblk, BS));
    bwrite(jblk(pos + 1 + n), cblk);
    fsync(F.fd);

    /* Step 4: checkpoint: the blocks go home and the log is empty again. */
    for (int i = 0; i < n; i++)
        bwrite(F.txblk[i], F.txdata[i]);
    fsync(F.fd);
    wb32(F.jsb, 28, 0);
    wb32(F.jsb, 24, F.tid + 1);
    jsb_write();
    fprintf(stderr, "journal: transaction %u committed and checkpointed (%d blocks)\n", F.tid, n);
    F.tid++;
    clear_tx();
    return 0;
}

/* End an operation: commit on success, drop all changes on failure. */
int fs_done(int rc)
{
    if (rc < 0) {
        if (F.ntx)
            fprintf(stderr, "journal: operation failed, %d changed blocks dropped\n", F.ntx);
        clear_tx();
        reload_meta();
        return rc;
    }
    int c = commit();
    return c < 0 ? c : rc;
}
