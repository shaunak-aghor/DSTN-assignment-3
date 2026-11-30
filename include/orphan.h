#ifndef EXT4FUSE_ORPHAN_H
#define EXT4FUSE_ORPHAN_H

#include "common.h"

/*
 * The orphan list (presentation 2.5, "Orphan inodes"): inodes whose last name is
 * gone but which may not be freed yet. The list starts at s_last_orphan in the
 * superblock and is linked through i_dtime (unused while the inode is alive).
 * At mount, after journal recovery, orphan_cleanup finishes what a crash left:
 *   - link count 0: delete the inode and its blocks;
 *   - link count > 0: an unfinished truncate; cut the file to i_size.
 */

/* Put inode ino at the head of the orphan list. Returns 0 or a negative errno. */
int orphan_add(struct fs *fs, uint32_t ino);

/* Take inode ino off the orphan list. Returns 0, -ENOENT, or a negative errno. */
int orphan_del(struct fs *fs, uint32_t ino);

/*
 * Step 4 of the mount sequence (2.5): walk the list from s_last_orphan and finish
 * each pending delete or truncate; the list is empty afterwards. Each inode is taken
 * off the list and finished in its own transaction, so a long list never has to fit
 * in the log at once, and a crash in between leaves the rest of the list intact.
 * Returns -EIO for a non-empty list on an image without a journal.
 * count: output, number of inodes processed.
 */
int orphan_cleanup(struct fs *fs, uint32_t *count);

/* Note that inode ino was opened (create, open). */
int orphan_note_open(struct fs *fs, uint32_t ino);

/*
 * Note that inode ino was closed. Returns true if no open file refers to it
 * any more.
 */
bool orphan_note_close(struct fs *fs, uint32_t ino);

/* True if at least one open file refers to inode ino. */
bool orphan_is_open(const struct fs *fs, uint32_t ino);

#endif
