/*
 * POSIX operations that change the file system: create, mkdir, unlink, rmdir,
 * write and truncate. Each one is built from the lower layers (path, directory,
 * file, allocation). In milestone M3 each one becomes one journal transaction.
 */
#include "fsops.h"
#include "alloc.h"
#include "byteorder.h"
#include "dir.h"
#include "ext4_disk.h"
#include "extent.h"
#include "file.h"
#include "fs.h"
#include "inode.h"
#include "log.h"
#include "namei.h"

#include <string.h>
#include <time.h>

/* Bytes used in the extra inode area by our inodes (as mkfs.ext4 does). */
#define NEW_EXTRA_ISIZE 32u

/* A directory with this many links cannot get another subdirectory (1.4). */
#define MAX_LINKS 65000u

/* Fill a new inode: type and permissions, owner, times, link count, extent tree. */
static void init_new_inode(struct ext4_inode *inode, uint32_t mode, const struct fs_caller *who,
                           uint16_t links)
{
    uint32_t now = (uint32_t)time(NULL);

    memset(inode, 0, sizeof(*inode));
    set_le16(&inode->i_mode, (uint16_t)mode);
    set_le16(&inode->i_uid, (uint16_t)(who->uid & 0xFFFFu));
    set_le16(&inode->l_i_uid_high, (uint16_t)(who->uid >> 16));
    set_le16(&inode->i_gid, (uint16_t)(who->gid & 0xFFFFu));
    set_le16(&inode->l_i_gid_high, (uint16_t)(who->gid >> 16));
    set_le32(&inode->i_atime, now);
    set_le32(&inode->i_ctime, now);
    set_le32(&inode->i_mtime, now);
    set_le32(&inode->i_crtime, now);
    set_le16(&inode->i_links_count, links);
    set_le16(&inode->i_extra_isize, (uint16_t)NEW_EXTRA_ISIZE);
    ext_init_root(inode);
}

/* Add delta to the link count of inode ino and set its ctime. */
static int add_links(struct fs *fs, uint32_t ino, int delta)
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

/* Free every block of inode ino, set its link count to 0 and free the inode. */
static int release_inode(struct fs *fs, uint32_t ino, bool is_dir)
{
    struct ext4_inode inode;
    int rc = inode_read(fs, ino, &inode);

    if (rc < 0) {
        return rc;
    }
    if (inode_uses_extents(&inode)) {
        rc = ext_remove_from(fs, ino, &inode, 0u);
        if (rc < 0) {
            return rc;
        }
    }
    set_le16(&inode.i_links_count, 0u);
    set_le32(&inode.i_size_lo, 0u);
    set_le32(&inode.i_size_high, 0u);
    rc = inode_write(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }
    return ifree(fs, ino, is_dir);
}

int fs_create(struct fs *fs, const char *path, uint32_t mode, const struct fs_caller *who,
              uint32_t *ino)
{
    char name[NAMEI_NAME_MAX + 1u];
    struct ext4_inode inode;
    uint32_t parent = 0;
    uint32_t existing = 0;
    uint32_t new_ino = 0;
    uint32_t file_mode = (mode & 07777u) | 0100000u;
    int rc = 0;

    rc = namei_parent(fs, path, &parent, name);
    if (rc < 0) {
        return rc;
    }
    if (dir_lookup(fs, parent, name, &existing) == 0) {
        return -EEXIST;
    }

    /* Inode in the parent's group (1.2), then the name in the parent (1.4). */
    rc = ialloc(fs, parent, false, &new_ino);
    if (rc < 0) {
        return rc;
    }
    init_new_inode(&inode, file_mode, who, 1u);
    rc = inode_write(fs, new_ino, &inode);
    if (rc == 0) {
        rc = dir_add(fs, parent, name, new_ino, EXT4_FT_REG_FILE);
    }
    if (rc < 0) {
        release_inode(fs, new_ino, false);
        return rc;
    }

    *ino = new_ino;
    return 0;
}

int fs_mkdir(struct fs *fs, const char *path, uint32_t mode, const struct fs_caller *who)
{
    char name[NAMEI_NAME_MAX + 1u];
    struct ext4_inode dir;
    struct ext4_inode parent_inode;
    uint32_t parent = 0;
    uint32_t existing = 0;
    uint32_t dir_ino = 0;
    uint32_t dir_mode = (mode & 07777u) | 040000u;
    int rc = 0;

    rc = namei_parent(fs, path, &parent, name);
    if (rc < 0) {
        return rc;
    }
    if (dir_lookup(fs, parent, name, &existing) == 0) {
        return -EEXIST;
    }
    rc = inode_read(fs, parent, &parent_inode);
    if (rc < 0) {
        return rc;
    }
    if (le16(parent_inode.i_links_count) >= MAX_LINKS) {
        return -EMLINK;
    }

    /* Two links: the entry in the parent and its own ".". */
    rc = ialloc(fs, parent, true, &dir_ino);
    if (rc < 0) {
        return rc;
    }
    init_new_inode(&dir, dir_mode, who, 2u);
    rc = dir_init(fs, dir_ino, &dir, parent);
    if (rc == 0) {
        rc = inode_write(fs, dir_ino, &dir);
    }
    if (rc == 0) {
        rc = dir_add(fs, parent, name, dir_ino, EXT4_FT_DIR);
    }
    if (rc < 0) {
        release_inode(fs, dir_ino, true);
        return rc;
    }

    /* The new ".." is one more link to the parent. */
    return add_links(fs, parent, 1);
}

int fs_unlink(struct fs *fs, const char *path)
{
    char name[NAMEI_NAME_MAX + 1u];
    struct ext4_inode inode;
    uint32_t parent = 0;
    uint32_t ino = 0;
    uint32_t removed = 0;
    int rc = 0;

    rc = namei_parent(fs, path, &parent, name);
    if (rc < 0) {
        return rc;
    }
    rc = dir_lookup(fs, parent, name, &ino);
    if (rc < 0) {
        return rc;
    }
    rc = inode_read(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }
    if (inode_is_dir(&inode)) {
        return -EISDIR;
    }

    if (fs->readonly) {
        return -EROFS;
    }

    /* Remove the name, then drop one link; the last link frees the inode (1.4). */
    rc = dir_remove(fs, parent, name, &removed);
    if (rc < 0) {
        return rc;
    }
    if (le16(inode.i_links_count) <= 1u) {
        return release_inode(fs, ino, false);
    }
    return add_links(fs, ino, -1);
}

int fs_rmdir(struct fs *fs, const char *path)
{
    char name[NAMEI_NAME_MAX + 1u];
    struct ext4_inode inode;
    uint32_t parent = 0;
    uint32_t ino = 0;
    uint32_t removed = 0;
    int empty = 0;
    int rc = 0;

    rc = namei_parent(fs, path, &parent, name);
    if (rc == -EINVAL) {
        /* "/" has no parent entry and cannot be removed. */
        return -EBUSY;
    }
    if (rc < 0) {
        return rc;
    }
    rc = dir_lookup(fs, parent, name, &ino);
    if (rc < 0) {
        return rc;
    }
    rc = inode_read(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }
    if (!inode_is_dir(&inode)) {
        return -ENOTDIR;
    }
    empty = dir_is_empty(fs, ino);
    if (empty < 0) {
        return empty;
    }
    if (empty == 0) {
        return -ENOTEMPTY;
    }
    if (fs->readonly) {
        return -EROFS;
    }

    rc = dir_remove(fs, parent, name, &removed);
    if (rc < 0) {
        return rc;
    }
    rc = release_inode(fs, ino, true);
    if (rc < 0) {
        return rc;
    }

    /* Its ".." no longer points to the parent. */
    return add_links(fs, parent, -1);
}

ssize_t fs_write(struct fs *fs, uint32_t ino, const char *buf, size_t size, off_t off)
{
    if (off < 0) {
        return -EINVAL;
    }
    return file_write(fs, ino, buf, size, (uint64_t)off);
}

int fs_truncate(struct fs *fs, uint32_t ino, off_t size)
{
    if (size < 0) {
        return -EINVAL;
    }
    return file_truncate(fs, ino, (uint64_t)size);
}
