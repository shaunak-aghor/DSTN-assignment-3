#ifndef DISK_H
#define DISK_H

// image I/O, superblock, inodes, bitmaps, and extents

#include "ext4.h"

uint32_t crc32c(uint32_t crc, const void *buf, size_t len);
int bread(uint32_t blk, void *buf);
int bwrite(uint32_t blk, const void *buf);
int fs_load(const char *path, int writable);
int fs_open(const char *path);
void fs_close(void);
void reload_meta(void);
void sb_csum(void);
void gd_csum(uint32_t g);
uint8_t *gd(uint32_t g);
uint32_t inode_seed(uint32_t ino, const uint8_t *in);
int iread(uint32_t ino, uint8_t *in);
int iwrite(uint32_t ino, uint8_t *in);
void load_bitmap(uint32_t g, int inodes, uint8_t *buf);
uint32_t balloc(uint32_t goal);
void bfree(uint32_t blk, uint32_t len);
uint32_t ialloc(int is_dir);
void ifree(uint32_t ino, int is_dir);
uint32_t bmap(const uint8_t *in, uint32_t lblk);
int ext_add(uint32_t ino, uint8_t *in, uint32_t lblk, uint32_t pblk);
void ext_truncate(uint32_t ino, uint8_t *in, uint32_t nblocks);
uint64_t isize(const uint8_t *in);
void set_isize(uint8_t *in, uint64_t size);

#endif
