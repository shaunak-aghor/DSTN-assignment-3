#ifndef EXT4FUSE_JBD2_DISK_H
#define EXT4FUSE_JBD2_DISK_H

#include <stdint.h>

/*
 * On-disk structures and constants for the JBD2 journal (presentation, 2.3).
 * All integer fields in this file are stored on disk in big-endian byte order
 * and must be accessed using be16/be32/be64 and set_be* from byteorder.h.
 */

#define JBD2_MAGIC_NUMBER 0xC03B3998u

/* Block types (h_blocktype) */
#define JBD2_DESCRIPTOR_BLOCK 1u
#define JBD2_COMMIT_BLOCK     2u
#define JBD2_SUPERBLOCK_V1    3u
#define JBD2_SUPERBLOCK_V2    4u
#define JBD2_REVOKE_BLOCK     5u

/* Descriptor block tag flags (t_flags) */
#define JBD2_FLAG_ESCAPE    0x1u
#define JBD2_FLAG_SAME_UUID 0x2u
#define JBD2_FLAG_DELETED   0x4u
#define JBD2_FLAG_LAST_TAG  0x8u

/* Compatible feature flags (s_feature_compat): the old, v1 commit-block checksum. */
#define JBD2_FEATURE_COMPAT_CHECKSUM 0x00000001u

/* Incompatible feature flags (s_feature_incompat) */
#define JBD2_FEATURE_INCOMPAT_REVOKE  0x00000001u
#define JBD2_FEATURE_INCOMPAT_64BIT   0x00000002u
#define JBD2_FEATURE_INCOMPAT_CSUM_V2 0x00000008u
#define JBD2_FEATURE_INCOMPAT_CSUM_V3 0x00000010u

/* Checksum algorithm identifiers (s_checksum_type / h_chksum_type) */
#define JBD2_CRC32C_CHKSUM 4u

/* Standard 12-byte header at the start of every journal metadata block. */
typedef struct journal_header_s {
    uint32_t h_magic;
    uint32_t h_blocktype;
    uint32_t h_sequence;
} journal_header_t;

_Static_assert(sizeof(journal_header_t) == 12, "journal_header_t must be 12 bytes");

/* Journal superblock at logical block 0 of inode 8 (1024 bytes). */
typedef struct journal_superblock_s {
    journal_header_t s_header;           /* 0x000 */
    uint32_t s_blocksize;                /* 0x00C: journal block size */
    uint32_t s_maxlen;                   /* 0x010: total blocks in journal */
    uint32_t s_first;                    /* 0x014: first block of log (1) */
    uint32_t s_sequence;                 /* 0x018: first commit ID expected */
    uint32_t s_start;                    /* 0x01C: journal block of log start (0 = empty) */
    uint32_t s_errno;                    /* 0x020: error value */
    uint32_t s_feature_compat;           /* 0x024 */
    uint32_t s_feature_incompat;         /* 0x028 */
    uint32_t s_feature_ro_compat;        /* 0x02C */
    uint8_t  s_uuid[16];                 /* 0x030: 128-bit journal UUID */
    uint32_t s_nr_users;                 /* 0x040: number of fs sharing journal */
    uint32_t s_dynsuper;                 /* 0x044: block of dynamic superblock copy */
    uint32_t s_max_transaction;          /* 0x048: limit of journal blocks per tx */
    uint32_t s_max_trans_data;           /* 0x04C: limit of data blocks per tx */
    uint8_t  s_checksum_type;            /* 0x050: checksum algorithm */
    uint8_t  s_padding2[3];              /* 0x051 */
    uint32_t s_num_fc_blks;              /* 0x054: fast commit blocks */
    uint32_t s_head;                     /* 0x058: head block for fast commit */
    uint32_t s_padding[40];              /* 0x05C */
    uint32_t s_checksum;                 /* 0x0FC: CRC32C of journal superblock */
    uint8_t  s_users[16 * 48];           /* 0x100: ids of fs sharing journal */
} journal_superblock_t;

_Static_assert(sizeof(journal_superblock_t) == 1024, "journal_superblock_t must be 1024 bytes");

/* Descriptor block tag (CSUM_V3 format, 16 bytes). */
typedef struct journal_block_tag3_s {
    uint32_t t_blocknr;
    uint32_t t_flags;
    uint32_t t_blocknr_high;
    uint32_t t_checksum;
} journal_block_tag3_t;

_Static_assert(sizeof(journal_block_tag3_t) == 16, "journal_block_tag3_t must be 16 bytes");

/* 4-byte checksum tail at the end of descriptor and revoke blocks. */
typedef struct jbd2_journal_block_tail_s {
    uint32_t t_checksum;
} jbd2_journal_block_tail_t;

_Static_assert(sizeof(jbd2_journal_block_tail_t) == 4,
               "jbd2_journal_block_tail_t must be 4 bytes");

/* Commit block header (64 bytes including explicit 4-byte tail padding). */
struct commit_header {
    journal_header_t h_header;           /* 0x00 */
    uint8_t  h_chksum_type;              /* 0x0C */
    uint8_t  h_chksum_size;              /* 0x0D */
    uint8_t  h_padding[2];               /* 0x0E */
    uint32_t h_chksum[8];                /* 0x10 */
    uint64_t h_commit_sec;               /* 0x30 */
    uint32_t h_commit_nsec;              /* 0x38 */
    uint32_t h_padding2;                 /* 0x3C */
};

_Static_assert(sizeof(struct commit_header) == 64, "commit_header must be 64 bytes");

/*
 * Revoke block header (16 bytes), followed by big-endian block numbers:
 * 64-bit when JBD2_FEATURE_INCOMPAT_64BIT is set, or 32-bit when clear.
 */
typedef struct jbd2_journal_revoke_header_s {
    journal_header_t r_header;
    uint32_t r_count;
} jbd2_journal_revoke_header_t;

_Static_assert(sizeof(jbd2_journal_revoke_header_t) == 16,
               "jbd2_journal_revoke_header_t must be 16 bytes");

#endif
