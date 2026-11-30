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
#include "journal.h"
#include "log.h"
#include "namei.h"
#include "orphan.h"

#include <string.h>
#include <sys/stat.h>
#include <time.h>

/*
 * End the transaction of one operation (presentation 2.3, "Our design: synchronous,
 * one operation per transaction"): commit on success, so the change is durable when
 * the operation returns; on failure drop it, so nothing of it reaches the disk.
 */
static int finish_tx(struct fs *fs, int rc)
{
    if (rc < 0) {
        jnl_abort(fs);
        return rc;
    }
    return jnl_commit(fs);
}

/* A directory with this many links cannot get another subdirectory (1.4). */
#define MAX_LINKS 65000u

/* A new inode owned by the caller, with an empty extent tree. */
static void init_new_inode(struct ext4_inode *inode, uint32_t mode, const struct fs_caller *who,
                           uint16_t links)
{
    inode_init_new(inode, (uint16_t)mode, who->uid, who->gid, links);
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

static int create_op(struct fs *fs, const char *path, uint32_t mode,
                     const struct fs_caller *who, uint32_t *ino)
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
        file_release(fs, new_ino, false);
        return rc;
    }

    *ino = new_ino;
    return 0;
}

static int mkdir_op(struct fs *fs, const char *path, uint32_t mode,
                    const struct fs_caller *who)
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
        file_release(fs, dir_ino, true);
        return rc;
    }

    /* The new ".." is one more link to the parent. */
    return add_links(fs, parent, 1);
}

static int unlink_op(struct fs *fs, const char *path)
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
    if (le16(inode.i_links_count) > 1u) {
        return add_links(fs, ino, -1);
    }

    /* Still open: keep the inode on the orphan list until the last close (2.5). */
    if (orphan_is_open(fs, ino)) {
        rc = add_links(fs, ino, -1);
        if (rc < 0) {
            return rc;
        }
        return orphan_add(fs, ino);
    }
    return file_release(fs, ino, false);
}

static int rmdir_op(struct fs *fs, const char *path)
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
    rc = file_release(fs, ino, true);
    if (rc < 0) {
        return rc;
    }

    /* Its ".." no longer points to the parent. */
    return add_links(fs, parent, -1);
}

ssize_t fs_write(struct fs *fs, uint32_t ino, const char *buf, size_t size, off_t off)
{
    ssize_t done = 0;
    int rc = 0;

    if (off < 0) {
        return -EINVAL;
    }
    rc = jnl_begin(fs);
    if (rc < 0) {
        return rc;
    }
    done = file_write(fs, ino, buf, size, (uint64_t)off);
    if (done < 0) {
        jnl_abort(fs);
        return done;
    }
    /* Also a partial write is committed: those bytes and blocks are now in the file. */
    rc = jnl_commit(fs);
    if (rc < 0) {
        return rc;
    }
    return done;
}

int fs_truncate(struct fs *fs, uint32_t ino, off_t size)
{
    int rc = 0;

    if (size < 0) {
        return -EINVAL;
    }
    rc = jnl_begin(fs);
    if (rc < 0) {
        return rc;
    }
    rc = file_truncate(fs, ino, (uint64_t)size);
    return finish_tx(fs, rc);
}

int fs_link(struct fs *fs, const char *existing_path, const char *new_path)
{
    int rc = 0;

    rc = jnl_begin(fs);
    if (rc < 0) {
        return rc;
    }
    rc = do_link(fs, existing_path, new_path);
    return finish_tx(fs, rc);
}

int fs_symlink(struct fs *fs, const char *target, const char *link_path,
               const struct fs_caller *who)
{
    int rc = 0;

    rc = jnl_begin(fs);
    if (rc < 0) {
        return rc;
    }
    rc = do_symlink(fs, target, link_path, who->uid, who->gid);
    return finish_tx(fs, rc);
}

int fs_rename(struct fs *fs, const char *old_path, const char *new_path, uint32_t flags)
{
    int rc = 0;

    rc = jnl_begin(fs);
    if (rc < 0) {
        return rc;
    }
    rc = do_rename(fs, old_path, new_path, flags);
    return finish_tx(fs, rc);
}

/* Read the inode named by path, without following a link in the last component. */
static int read_by_path(struct fs *fs, const char *path, uint32_t *ino,
                        struct ext4_inode *inode)
{
    int rc = namei(fs, path, EXT4_ROOT_INO, false, ino);

    if (rc < 0) {
        return rc;
    }
    return inode_read(fs, *ino, inode);
}

/* The range of an ext4 time with two epoch bits: -2^31 .. 2^34 - 2^31 - 1. */
#define EXT4_TIME_MIN (-2147483648ll)
#define EXT4_TIME_MAX (17179869184ll - 2147483648ll - 1ll)

/*
 * Store seconds and nanoseconds in a time field and its *_extra field: the low
 * 32 bits of the seconds go to the base (read back as signed), the rest as two
 * epoch bits, and the nanoseconds in bits 2..31 (ext4 documentation, "Inode
 * Timestamps"; the reverse of decode_seconds in fsops.c).
 */
static void encode_time(uint32_t *base, uint32_t *extra, int64_t sec, long nsec)
{
    int64_t low = 0;
    int64_t epoch = 0;
    uint32_t extra_value = 0;

    /* Clamp to what the fields can hold, as Linux does. */
    if (sec < EXT4_TIME_MIN) {
        sec = EXT4_TIME_MIN;
    }
    if (sec > EXT4_TIME_MAX) {
        sec = EXT4_TIME_MAX;
    }
    low = (int64_t)(int32_t)(uint32_t)((uint64_t)sec & 0xFFFFFFFFu);
    epoch = (sec - low) / 4294967296ll;
    extra_value = ((uint32_t)nsec << 2) | ((uint32_t)epoch & 3u);

    set_le32(base, (uint32_t)((uint64_t)sec & 0xFFFFFFFFu));
    set_le32(extra, extra_value);
}

/* True if t is UTIME_NOW, UTIME_OMIT, or has nanoseconds in 0..999999999. */
static bool valid_nsec(const struct timespec *t)
{
    if (t->tv_nsec == UTIME_NOW || t->tv_nsec == UTIME_OMIT) {
        return true;
    }
    return t->tv_nsec >= 0 && t->tv_nsec <= 999999999L;
}

static int chmod_op(struct fs *fs, const char *path, uint32_t mode)
{
    struct ext4_inode inode;
    uint32_t ino = 0;
    uint16_t old_mode = 0;
    uint16_t new_mode = 0;
    int rc = read_by_path(fs, path, &ino, &inode);

    if (rc < 0) {
        return rc;
    }
    /* Keep the type bits (0xF000), replace the permission bits (07777). */
    old_mode = le16(inode.i_mode);
    new_mode = (uint16_t)((old_mode & 0xF000u) | (mode & 07777u));
    set_le16(&inode.i_mode, new_mode);
    set_le32(&inode.i_ctime, (uint32_t)time(NULL));
    return inode_write(fs, ino, &inode);
}

static int chown_op(struct fs *fs, const char *path, uint32_t uid, uint32_t gid)
{
    struct ext4_inode inode;
    uint32_t ino = 0;
    int rc = read_by_path(fs, path, &ino, &inode);

    if (rc < 0) {
        return rc;
    }
    if (uid != FS_ID_UNCHANGED) {
        set_le16(&inode.i_uid, (uint16_t)(uid & 0xFFFFu));
        set_le16(&inode.l_i_uid_high, (uint16_t)(uid >> 16));
    }
    if (gid != FS_ID_UNCHANGED) {
        set_le16(&inode.i_gid, (uint16_t)(gid & 0xFFFFu));
        set_le16(&inode.l_i_gid_high, (uint16_t)(gid >> 16));
    }
    set_le32(&inode.i_ctime, (uint32_t)time(NULL));
    return inode_write(fs, ino, &inode);
}

static int utimens_op(struct fs *fs, const char *path, const struct timespec times[2])
{
    struct ext4_inode inode;
    struct timespec now;
    struct timespec atime;
    struct timespec mtime;
    uint32_t ino = 0;
    int rc = 0;

    if (!valid_nsec(&times[0]) || !valid_nsec(&times[1])) {
        return -EINVAL;
    }
    rc = read_by_path(fs, path, &ino, &inode);
    if (rc < 0) {
        return rc;
    }
    clock_gettime(CLOCK_REALTIME, &now);
    atime = times[0];
    mtime = times[1];
    if (atime.tv_nsec == UTIME_NOW) {
        atime = now;
    }
    if (mtime.tv_nsec == UTIME_NOW) {
        mtime = now;
    }

    if (atime.tv_nsec != UTIME_OMIT) {
        encode_time(&inode.i_atime, &inode.i_atime_extra, (int64_t)atime.tv_sec, atime.tv_nsec);
    }
    if (mtime.tv_nsec != UTIME_OMIT) {
        encode_time(&inode.i_mtime, &inode.i_mtime_extra, (int64_t)mtime.tv_sec, mtime.tv_nsec);
    }
    encode_time(&inode.i_ctime, &inode.i_ctime_extra, (int64_t)now.tv_sec, now.tv_nsec);
    return inode_write(fs, ino, &inode);
}

int fs_create(struct fs *fs, const char *path, uint32_t mode, const struct fs_caller *who,
              uint32_t *ino)
{
    int rc = 0;

    rc = jnl_begin(fs);
    if (rc < 0) {
        return rc;
    }
    rc = create_op(fs, path, mode, who, ino);
    return finish_tx(fs, rc);
}

int fs_mkdir(struct fs *fs, const char *path, uint32_t mode, const struct fs_caller *who)
{
    int rc = 0;

    rc = jnl_begin(fs);
    if (rc < 0) {
        return rc;
    }
    rc = mkdir_op(fs, path, mode, who);
    return finish_tx(fs, rc);
}

int fs_unlink(struct fs *fs, const char *path)
{
    int rc = 0;

    rc = jnl_begin(fs);
    if (rc < 0) {
        return rc;
    }
    rc = unlink_op(fs, path);
    return finish_tx(fs, rc);
}

int fs_rmdir(struct fs *fs, const char *path)
{
    int rc = 0;

    rc = jnl_begin(fs);
    if (rc < 0) {
        return rc;
    }
    rc = rmdir_op(fs, path);
    return finish_tx(fs, rc);
}

int fs_chmod(struct fs *fs, const char *path, uint32_t mode)
{
    int rc = 0;

    rc = jnl_begin(fs);
    if (rc < 0) {
        return rc;
    }
    rc = chmod_op(fs, path, mode);
    return finish_tx(fs, rc);
}

int fs_chown(struct fs *fs, const char *path, uint32_t uid, uint32_t gid)
{
    int rc = 0;

    rc = jnl_begin(fs);
    if (rc < 0) {
        return rc;
    }
    rc = chown_op(fs, path, uid, gid);
    return finish_tx(fs, rc);
}

int fs_utimens(struct fs *fs, const char *path, const struct timespec times[2])
{
    int rc = 0;

    rc = jnl_begin(fs);
    if (rc < 0) {
        return rc;
    }
    rc = utimens_op(fs, path, times);
    return finish_tx(fs, rc);
}

int fs_file_opened(struct fs *fs, uint32_t ino)
{
    int rc = orphan_note_open(fs, ino);

    if (rc < 0) {
        LOG_ERR("open: cannot record that inode %u is open: %d", ino, rc);
    }
    return rc;
}

int fs_release(struct fs *fs, uint32_t ino)
{
    struct ext4_inode inode;
    int rc = 0;

    if (!orphan_note_close(fs, ino)) {
        return 0;
    }
    rc = inode_read(fs, ino, &inode);
    if (rc < 0 || le16(inode.i_links_count) != 0u) {
        return rc;
    }

    /* The last close of an unlinked file: take it off the orphan list and free it. */
    rc = jnl_begin(fs);
    if (rc < 0) {
        return rc;
    }
    rc = orphan_del(fs, ino);
    if (rc == 0) {
        rc = file_release(fs, ino, false);
    }
    return finish_tx(fs, rc);
}
