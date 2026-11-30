#ifndef EXT4FUSE_SUPER_H
#define EXT4FUSE_SUPER_H

#include "common.h"
#include "ext4_disk.h"

#define EXT4_SUPPORTED_INCOMPAT \
    (EXT4_FEATURE_INCOMPAT_FILETYPE | \
     EXT4_FEATURE_INCOMPAT_RECOVER | \
     EXT4_FEATURE_INCOMPAT_EXTENTS)

#define EXT4_SUPPORTED_RO_COMPAT \
    (EXT4_FEATURE_RO_COMPAT_SPARSE_SUPER | \
     EXT4_FEATURE_RO_COMPAT_LARGE_FILE | \
     EXT4_FEATURE_RO_COMPAT_HUGE_FILE | \
     EXT4_FEATURE_RO_COMPAT_DIR_NLINK | \
     EXT4_FEATURE_RO_COMPAT_EXTRA_ISIZE | \
     EXT4_FEATURE_RO_COMPAT_METADATA_CSUM)

/* Return the 64-bit total block count from s_blocks_count_lo and s_blocks_count_hi. */
uint64_t sb_blocks_count(const struct ext4_super_block *sb);

/* Return the 64-bit free block count from s_free_blocks_count_lo */
uint64_t sb_free_blocks_count(const struct ext4_super_block *sb);

/* Return the 64-bit reserved block count from s_r_blocks_count_lo */
uint64_t sb_r_blocks_count(const struct ext4_super_block *sb);

/* Update s_free_blocks_count_lo and s_free_blocks_count_hi in sb. */
void sb_set_free_blocks_count(struct ext4_super_block *sb, uint64_t count);

/* Read the superblock at byte offest 1024, validate magic, geometry, inode size */
int sb_load(struct fs *fs);

/* find a valid sparse-super backup, restore the primary GDT and superblock */
int sb_restore_from_backup(struct fs *fs);

/* Write fs->sb back to byte 1024 of the image */
int sb_write(struct fs *fs);

/* Load all group descriptors from the block after the superblock into fs->gd */
int gdt_load(struct fs *fs);

/* Load and verify the GDT copy following backup group backup_group's superblock */
int gdt_load_backup(struct fs *fs, uint32_t backup_group);

/* Free the in-memory group descriptor table in fs->gd. */
void gdt_free(struct fs *fs);

/* Return a pointer to the group descriptor for group, or NULL if out of range. */
struct ext4_group_desc *gd_get(const struct fs *fs, uint32_t group);

/* Return the block bitmap block number for group (0 if group is invalid). */
uint32_t gd_block_bitmap(const struct fs *fs, uint32_t group);

/* Return the inode bitmap block number for group (0 if group is invalid). */
uint32_t gd_inode_bitmap(const struct fs *fs, uint32_t group);

/* Return the inode table start block number for group (0 if group is invalid). */
uint32_t gd_inode_table(const struct fs *fs, uint32_t group);

/* Return the first block number of block group g. */
uint32_t group_first_block(const struct fs *fs, uint32_t group);

/* Return true if block group g holds a superblock and GDT copy under sparse_super */
bool group_has_super(uint32_t group);

/* write the in-memory descriptor of group */
int gd_write(struct fs *fs, uint32_t group);

/* Write all verified in-memory group descriptors to the primary GDT */
int gdt_write_all(struct fs *fs);

/* Return the number of blocks that the group descriptor table occupies. */
uint32_t gdt_block_count(const struct fs *fs);

#endif
