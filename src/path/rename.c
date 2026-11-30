#include "namei.h"
#include "byteorder.h"
#include "dir.h"
#include "ext4_disk.h"
#include "file.h"
#include "fs.h"
#include "inode.h"
#include "log.h"

#include <string.h>
#include <time.h>

/* One side of a rename: the parent directory, the name, and the inode it names. */
struct rename_end {
    uint32_t parent;
    char name[NAMEI_NAME_MAX + 1u];
    uint32_t ino;
    bool exists;
    bool is_dir;
};

/* Add delta to the link count of ino and set its ctime. */
static int change_links(struct fs *fs, uint32_t ino, int delta)
{
    struct ext4_inode inode;
    int links = 0;
    int rc = inode_read(fs, ino, &inode);

    if (rc < 0) {
        return rc;
    }
    links = (int)le16(inode.i_links_count) + delta;
    set_le16(&inode.i_links_count, (uint16_t)links);
    set_le32(&inode.i_ctime, (uint32_t)time(NULL));
    return inode_write(fs, ino, &inode);
}

/* Resolve one side: parent and name always, the inode if the name exists. */
static int resolve_end(struct fs *fs, const char *path, struct rename_end *end)
{
    struct ext4_inode inode;
    int rc = namei_parent(fs, path, &end->parent, end->name);

    if (rc < 0) {
        return rc;
    }
    end->exists = false;
    end->is_dir = false;
    rc = dir_lookup(fs, end->parent, end->name, &end->ino);
    if (rc == -ENOENT) {
        return 0;
    }
    if (rc < 0) {
        return rc;
    }
    rc = inode_read(fs, end->ino, &inode);
    if (rc < 0) {
        return rc;
    }
    end->exists = true;
    end->is_dir = inode_is_dir(&inode);
    return 0;
}

/*
 * Return -EINVAL if directory dir_ino is dir or an ancestor of dir: walk up from
 * dir through ".." to the root and look for dir_ino.
 */
static int check_not_inside(struct fs *fs, uint32_t dir_ino, uint32_t dir)
{
    uint32_t cur = dir;
    uint32_t parent = 0;
    uint32_t steps = 0;
    int rc = 0;

    while (steps < 65536u) {
        if (cur == dir_ino) {
            return -EINVAL;
        }
        if (cur == EXT4_ROOT_INO) {
            return 0;
        }
        rc = dir_lookup(fs, cur, "..", &parent);
        if (rc < 0) {
            return rc;
        }
        cur = parent;
        steps++;
    }
    LOG_ERR("rename: '..' chain does not reach the root");
    return -EIO;
}

/* Check whether the existing target may be replaced by the source. */
static int check_replace(struct fs *fs, const struct rename_end *from,
                         const struct rename_end *to)
{
    int empty = 0;

    if (!to->exists) {
        return 0;
    }
    if (from->is_dir && !to->is_dir) {
        return -ENOTDIR;
    }
    if (!from->is_dir && to->is_dir) {
        return -EISDIR;
    }
    if (to->is_dir) {
        empty = dir_is_empty(fs, to->ino);
        if (empty < 0) {
            return empty;
        }
        if (empty == 0) {
            return -ENOTEMPTY;
        }
    }
    return 0;
}

/* Remove the existing target: its entry, and one link (or the whole inode). */
static int remove_target(struct fs *fs, const struct rename_end *to)
{
    struct ext4_inode inode;
    uint32_t removed = 0;
    int rc = dir_remove(fs, to->parent, to->name, &removed);

    if (rc < 0) {
        return rc;
    }
    if (to->is_dir) {
        /* An empty directory: free it; its ".." no longer counts for the parent. */
        rc = file_release(fs, to->ino, true);
        if (rc < 0) {
            return rc;
        }
        return change_links(fs, to->parent, -1);
    }
    rc = inode_read(fs, to->ino, &inode);
    if (rc < 0) {
        return rc;
    }
    if (le16(inode.i_links_count) <= 1u) {
        return file_release(fs, to->ino, false);
    }
    return change_links(fs, to->ino, -1);
}

/* A directory that moved to another parent: new "..", parents' link counts. */
static int move_dir_parent(struct fs *fs, const struct rename_end *from, uint32_t new_parent)
{
    int rc = dir_set_dotdot(fs, from->ino, new_parent);

    if (rc < 0) {
        return rc;
    }
    rc = change_links(fs, from->parent, -1);
    if (rc < 0) {
        return rc;
    }
    return change_links(fs, new_parent, 1);
}

/*
 * A directory moving to a new parent gives that parent one more link (its ".."),
 * unless it replaces a directory there. Check the limit before changing anything.
 */
static int check_parent_room(struct fs *fs, const struct rename_end *from,
                             const struct rename_end *to)
{
    struct ext4_inode parent;
    int rc = 0;

    if (!from->is_dir || from->parent == to->parent || to->exists) {
        return 0;
    }
    rc = inode_read(fs, to->parent, &parent);
    if (rc < 0) {
        return rc;
    }
    if (le16(parent.i_links_count) >= NAMEI_MAX_LINKS) {
        return -EMLINK;
    }
    return 0;
}

int do_rename(struct fs *fs, const char *old_path, const char *new_path, uint32_t flags)
{
    struct rename_end from;
    struct rename_end to;
    struct ext4_inode inode;
    uint32_t removed = 0;
    int rc = 0;

    /* Only NOREPLACE is supported; EXCHANGE and any unknown bit are refused. */
    if ((flags & ~NAMEI_RENAME_NOREPLACE) != 0u) {
        return -EINVAL;
    }
    rc = resolve_end(fs, old_path, &from);
    if (rc < 0) {
        return rc;
    }
    if (!from.exists) {
        return -ENOENT;
    }
    /* "a/" must name a directory; namei_parent dropped the slash. */
    if (namei_has_trailing_slash(old_path) && !from.is_dir) {
        return -ENOTDIR;
    }
    rc = resolve_end(fs, new_path, &to);
    if (rc < 0) {
        return rc;
    }
    if (to.exists && (flags & NAMEI_RENAME_NOREPLACE) != 0u) {
        return -EEXIST;
    }
    if (namei_has_trailing_slash(new_path) && !from.is_dir) {
        return -ENOTDIR;
    }

    /* Two names of the same inode (or the same name): nothing to do (POSIX). */
    if (to.exists && to.ino == from.ino) {
        return 0;
    }
    if (from.is_dir) {
        rc = check_not_inside(fs, from.ino, to.parent);
        if (rc < 0) {
            return rc;
        }
    }
    rc = check_replace(fs, &from, &to);
    if (rc < 0) {
        return rc;
    }
    rc = check_parent_room(fs, &from, &to);
    if (rc < 0) {
        return rc;
    }

    /* Remove the old target, add the new name, then remove the old name. */
    if (to.exists) {
        rc = remove_target(fs, &to);
        if (rc < 0) {
            return rc;
        }
    }
    rc = inode_read(fs, from.ino, &inode);
    if (rc < 0) {
        return rc;
    }
    rc = dir_add(fs, to.parent, to.name, from.ino, dir_file_type(le16(inode.i_mode)));
    if (rc < 0) {
        return rc;
    }
    rc = dir_remove(fs, from.parent, from.name, &removed);
    if (rc < 0) {
        return rc;
    }
    if (from.is_dir && from.parent != to.parent) {
        rc = move_dir_parent(fs, &from, to.parent);
        if (rc < 0) {
            return rc;
        }
    }
    return change_links(fs, from.ino, 0);
}
