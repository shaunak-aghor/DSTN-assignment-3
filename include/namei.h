#ifndef EXT4FUSE_NAMEI_H
#define EXT4FUSE_NAMEI_H

#include "common.h"

/* Longest name of one path component (ext4_dir_entry_2.name_len is one byte). */
#define NAMEI_NAME_MAX 255u

// Most symbolic links followed while resolving one path (the Linux value, 1.4).
#define NAMEI_MAX_SYMLINKS 40u

// resolve path to an inode number
int namei(struct fs *fs, const char *path, uint32_t start, bool follow_last,
          uint32_t *out_ino);

// Split path into its parent directry and last component, and resolve the parent
int namei_parent(struct fs *fs, const char *path, uint32_t *dir_ino, char *name);

// True if path ends with '/' after at least one component
bool namei_has_trailing_slash(const char *path);

// read the target of symbolic link ino
int do_readlink(struct fs *fs, uint32_t ino, char *buf, size_t size);

/* A file can have at most this many hard links (i_links_count is 16 bits; 1.4). */
#define NAMEI_MAX_LINKS 65000u

// Make new_path a second name of existing_path
int do_link(struct fs *fs, const char *existing_path, const char *new_path);

// create the symbolic link link_path with the given target
int do_symlink(struct fs *fs, const char *target, const char *link_path, uint32_t uid,
               uint32_t gid);

// rename flags (the values of RENAME_NOREPLACE and RENAME_EXCHANGE in Linux).
#define NAMEI_RENAME_NOREPLACE 1u
#define NAMEI_RENAME_EXCHANGE 2u

// rename old_path to new_path
int do_rename(struct fs *fs, const char *old_path, const char *new_path, uint32_t flags);

#endif
