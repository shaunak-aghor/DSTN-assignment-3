#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "disk.h"
#include "journal.h"

#define JMAGIC 0xC03B3998u

/* map journal block index j to disk block */
static uint32_t jblk(uint32_t j)
{
    return bmap(F.jinode, j);
}

// read metadata block from current txn buffer if dirty, otherwise disk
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

// stage modified metadata block in current transaction
int mwrite(uint32_t blk, const void *buf)
{
    int i = 0;

    while (i < F.ntx && F.txblk[i] != blk) {
        i++;
    }
    if (i == MAX_TX) {
        return -ENOSPC;
    }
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
    for (int i = 0; i < F.ntx; i++) {
        free(F.txdata[i]);
    }
    F.ntx = 0;
}

// update journal sb csum and write it out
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

// replay committed txn from journal if present, returns 1 if anything is replayed
static int recover(void)
{
    uint8_t desc[BS], buf[BS];
    uint32_t homes[MAX_TX];
    uint32_t start = rb32(F.jsb, 28);
    uint32_t seq = rb32(F.jsb, 24);
    uint32_t n = 0;
    uint32_t off = 12;
    uint32_t flags = 0;
    int done = 0;

    if (start == 0) {
        fprintf(stderr, "journal: log is empty, nothing to replay\n");
        return 0;
    }

    fprintf(stderr, "journal: log is not empty (starts at block %u), recovering\n", start);
    bread(jblk(start), desc);

    if (rb32(desc, 0) == JMAGIC && rb32(desc, 4) == 1 && rb32(desc, 8) == seq) {
        // collect block tags from descriptor
        while (!(flags & 8) && n < MAX_TX) {
            homes[n] = rb32(desc, off);
            flags = rb32(desc, off + 4);
            if (flags & 2) {
                off += 16;
            } else {
                off += 32;
            }
            n++;
        }

        // only replay if matching commit block exists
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

    if (!done) {
        fprintf(stderr, "journal: last transaction has no commit block, ignored\n");
    }

    wb32(F.jsb, 28, 0);
    wb32(F.jsb, 24, seq + 1);
    jsb_write();
    return done;
}

// load journal inode 8, replay if dirty, enable CSUM_V3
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

    if (recover()) {
        reload_meta();
    }

    wb32(F.jsb, 36, rb32(F.jsb, 36) & ~1u);
    wb32(F.jsb, 40, (rb32(F.jsb, 40) & ~8u) | 0x10);
    F.jsb[0x50] = 4;
    jsb_write();

    F.tid = rb32(F.jsb, 24);
    return 0;
}

// write transaction to the journal, checkpoint blocks home, then clear log
static int commit(void)
{
    uint8_t blk0[BS], desc[BS], cblk[BS];
    uint32_t pos = F.jfirst;
    uint32_t off = 12;
    uint32_t seq = __builtin_bswap32(F.tid);
    int n;

    if (F.ntx == 0) {
        return 0;
    }

    for (uint32_t g = 0; g < F.groups; g++) {
        gd_csum(g);
    }
    mwrite(1, F.gdt);

    sb_csum();
    mread(0, blk0);
    memcpy(blk0 + 1024, F.sb, 1024);
    mwrite(0, blk0);
    n = F.ntx;

    // sync data blocks first and record log start
    fsync(F.fd);
    wb32(F.jsb, 28, pos);
    wb32(F.jsb, 24, F.tid);
    jsb_write();

    // write descriptor block and logged copies of metadata
    header(desc, 1);
    for (int i = 0; i < n; i++) {
        uint32_t tag_seed = crc32c(F.jseed, &seq, 4);
        uint32_t crc = crc32c(tag_seed, F.txdata[i], BS);
        uint32_t tflags = 0;
        if (i > 0) {
            tflags |= 2;
        }
        if (i == n - 1) {
            tflags |= 8;
        }
        wb32(desc, off, F.txblk[i]);
        wb32(desc, off + 4, tflags);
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

    /* write commit block so txn is durable */
    header(cblk, 2);
    wb32(cblk, 0x34, (uint32_t)time(NULL));
    wb32(cblk, 16, crc32c(F.jseed, cblk, BS));
    bwrite(jblk(pos + 1 + n), cblk);
    fsync(F.fd);

    // checkpoint blocks to their real locations and reset journal
    for (int i = 0; i < n; i++) {
        bwrite(F.txblk[i], F.txdata[i]);
    }
    fsync(F.fd);
    wb32(F.jsb, 28, 0);
    wb32(F.jsb, 24, F.tid + 1);
    jsb_write();
    fprintf(stderr, "journal: transaction %u committed and checkpointed (%d blocks)\n", F.tid, n);
    F.tid++;
    clear_tx();
    return 0;
}

// finish op: commit on sucess, discard txn on error
int fs_done(int rc)
{
    if (rc < 0) {
        if (F.ntx) {
            fprintf(stderr, "journal: operation failed, %d changed blocks dropped\n", F.ntx);
        }
        clear_tx();
        reload_meta();
        return rc;
    }

    int c = commit();
    if (c < 0) {
        return c;
    }
    return rc;
}
