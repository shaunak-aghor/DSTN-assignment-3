#ifndef EXT4FUSE_ORPHAN_H
#define EXT4FUSE_ORPHAN_H

#include "common.h"

/* the orphan list: inodes whose last name is gone but which may not be freed yet */

/* Put inode ino at the head of the orphan list. Return 0 or a negative errno. */
int orphan_add(struct fs *fs, uint32_t ino);

/* Take inode ino off the orphan list. Returns 0, -ENOENT, or a negative errno. */
int orphan_del(struct fs *fs, uint32_t ino);

/* Step 4 of the mount sequence */
int orphan_cleanup(struct fs *fs, uint32_t *count);

/* Note that inode ino was opened (create, open). */
int orphan_note_open(struct fs *fs, uint32_t ino);

/* Note that inode ino was closed. Returns true if no open file refers to it any more. */
bool orphan_note_close(struct fs *fs, uint32_t ino);

/* True if at least one open file refers to inode ino. */
bool orphan_is_open(const struct fs *fs, uint32_t ino);

#endif
