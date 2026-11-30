#include <stdlib.h>

#include "ops.h"
#include "dir.h"
#include "disk.h"

#define ATIME 1
#define CTIME 2
#define MTIME 4

// update chosen inode timestamps (sec + nsec)
static void set_times(uint8_t *in, int which, struct timespec ts)
{
    uint32_t extra = (uint32_t)ts.tv_nsec << 2;

    if (which & ATIME) {
        w32(in, 8, (uint32_t)ts.tv_sec);
        w32(in, 140, extra);
    }
    if (which & CTIME) {
        w32(in, 12, (uint32_t)ts.tv_sec);
        w32(in, 132, extra);
    }
    if (which & MTIME) {
        w32(in, 16, (uint32_t)ts.tv_sec);
        w32(in, 136, extra);
    }
}

static void touch(uint8_t *in, int which)
{
    struct timespec now;

    clock_gettime(CLOCK_REALTIME, &now);
    set_times(in, which, now);
}

static int file_type(uint16_t mode)
{
    if (S_ISDIR(mode)) {
        return 2;
    }
    if (S_ISLNK(mode)) {
        return 7;
    }
    return 1;
}

static void add_links(uint32_t ino, int delta)
{
    uint8_t in[ISIZE];

    iread(ino, in);
    w16(in, 26, r16(in, 26) + delta);
    touch(in, CTIME);
    iwrite(ino, in);
}

// allocate and init a new inode (still needs iwrite)
static int new_inode(mode_t mode, uid_t uid, gid_t gid, uint8_t *in, uint32_t *ino)
{
    *ino = ialloc(S_ISDIR(mode));
    if (!*ino) {
        return -ENOSPC;
    }

    memset(in, 0, ISIZE);
    w16(in, 0, mode);
    w16(in, 2, uid & 0xFFFF);
    w16(in, 120, uid >> 16);
    w16(in, 24, gid & 0xFFFF);
    w16(in, 122, gid >> 16);
    w16(in, 26, S_ISDIR(mode) ? 2 : 1);
    w16(in, 128, 32);

    if (!S_ISLNK(mode)) {
        w32(in, 32, EXTENTS_FL);
        w16(in, 40, 0xF30A);
        w16(in, 44, 4);
    }

    touch(in, ATIME | CTIME | MTIME);
    return 0;
}

// release all data blocks and free the inode
static void drop_inode(uint32_t ino, uint8_t *in)
{
    if (r32(in, 32) & EXTENTS_FL) {
        ext_truncate(ino, in, 0);
    }
    w16(in, 26, 0);
    w32(in, 20, (uint32_t)time(NULL));
    iwrite(ino, in);
    ifree(ino, S_ISDIR(r16(in, 0)));
}

int op_getattr(const char *path, struct stat *st)
{
    uint8_t in[ISIZE];
    uint32_t ino;
    int rc = resolve(path, &ino);

    if (rc < 0) {
        return rc;
    }
    iread(ino, in);
    memset(st, 0, sizeof(*st));
    st->st_ino = ino;
    st->st_mode = r16(in, 0);
    st->st_nlink = r16(in, 26);
    st->st_uid = r16(in, 2) | (uint32_t)r16(in, 120) << 16;
    st->st_gid = r16(in, 24) | (uint32_t)r16(in, 122) << 16;
    st->st_size = isize(in);
    st->st_blocks = r32(in, 28);
    st->st_blksize = BS;
    st->st_atim.tv_sec = (int32_t)r32(in, 8);
    st->st_atim.tv_nsec = r32(in, 140) >> 2;
    st->st_ctim.tv_sec = (int32_t)r32(in, 12);
    st->st_ctim.tv_nsec = r32(in, 132) >> 2;
    st->st_mtim.tv_sec = (int32_t)r32(in, 16);
    st->st_mtim.tv_nsec = r32(in, 136) >> 2;
    return 0;
}

int op_read(const char *path, char *buf, size_t size, off_t off)
{
    uint8_t in[ISIZE], blk[BS];
    uint32_t ino;
    size_t done = 0;
    int rc = resolve(path, &ino);

    if (rc < 0) {
        return rc;
    }
    iread(ino, in);

    if ((uint64_t)off >= isize(in)) {
        return 0;
    }
    if (off + size > isize(in)) {
        size = isize(in) - off;
    }

    while (done < size) {
        uint64_t pos = off + done;
        uint32_t p = bmap(in, pos / BS);
        uint32_t o = pos % BS;
        uint32_t n = BS - o;

        if (n > size - done) {
            n = size - done;
        }
        if (p) {
            bread(p, blk);
        } else {
            memset(blk, 0, BS);
        }
        memcpy(buf + done, blk + o, n);
        done += n;
    }
    return done;
}

int op_write(const char *path, const char *buf, size_t size, off_t off)
{
    uint8_t in[ISIZE], blk[BS];
    uint32_t ino;
    size_t done = 0;
    int rc = resolve(path, &ino);

    if (rc < 0) {
        return rc;
    }
    iread(ino, in);

    while (done < size) {
        uint64_t pos = off + done;
        uint32_t lblk = pos / BS;
        uint32_t o = pos % BS;
        uint32_t n = BS - o;
        uint32_t p = bmap(in, lblk);

        if (n > size - done) {
            n = size - done;
        }

        if (!p) {
            // hole here, alloc a block close to prev
            uint32_t goal;
            if (lblk > 0) {
                goal = bmap(in, lblk - 1) + 1;
            } else {
                goal = ((ino - 1) / F.ipg) * F.bpg;
            }
            p = balloc(goal);
            if (!p) {
                return -ENOSPC;
            }
            if (ext_add(ino, in, lblk, p) < 0) {
                return -EFBIG;
            }
            memset(blk, 0, BS);
        } else if (n < BS) {
            bread(p, blk);
        }

        memcpy(blk + o, buf + done, n);
        bwrite(p, blk);
        done += n;
    }

    if (off + size > isize(in)) {
        set_isize(in, off + size);
    }
    touch(in, CTIME | MTIME);
    iwrite(ino, in);
    return size;
}

int op_truncate(const char *path, off_t size)
{
    uint8_t in[ISIZE], blk[BS];
    uint32_t ino, p;
    int rc = resolve(path, &ino);

    if (rc < 0) {
        return rc;
    }
    iread(ino, in);
    ext_truncate(ino, in, (size + BS - 1) / BS);
    // zero tail of last block so extending later doesnt leak old data
    p = bmap(in, size / BS);
    if (size % BS && p) {
        bread(p, blk);
        memset(blk + size % BS, 0, BS - size % BS);
        bwrite(p, blk);
    }
    set_isize(in, size);
    touch(in, CTIME | MTIME);
    return iwrite(ino, in);
}

// helper for create/mkdir/symlink
static int make(const char *path, mode_t mode, uid_t uid, gid_t gid, uint8_t *in,
                uint32_t *ino, uint32_t *dir, char *name)
{
    int rc = resolve_parent(path, dir, name);

    if (rc < 0) {
        return rc;
    }
    if (dir_lookup(*dir, name)) {
        return -EEXIST;
    }
    return new_inode(mode, uid, gid, in, ino);
}

int op_create(const char *path, mode_t mode, uid_t uid, gid_t gid)
{
    uint8_t in[ISIZE];
    uint32_t ino, dir;
    char name[256];
    int rc = make(path, S_IFREG | (mode & 07777), uid, gid, in, &ino, &dir, name);

    if (rc < 0) {
        return rc;
    }
    iwrite(ino, in);
    return dir_add(dir, name, ino, 1);
}

int op_mkdir(const char *path, mode_t mode, uid_t uid, gid_t gid)
{
    uint8_t in[ISIZE];
    uint32_t ino, dir;
    char name[256];
    int rc = make(path, S_IFDIR | (mode & 07777), uid, gid, in, &ino, &dir, name);

    if (rc < 0) {
        return rc;
    }
    iwrite(ino, in);
    rc = dir_init(ino, dir);
    if (rc < 0) {
        return rc;
    }
    add_links(dir, 1);
    return dir_add(dir, name, ino, 2);
}

int op_symlink(const char *target, const char *path, uid_t uid, gid_t gid)
{
    uint8_t in[ISIZE];
    uint32_t ino, dir;
    char name[256];
    size_t len = strlen(target);
    int rc;

    if (len >= 60) {
        return -ENAMETOOLONG;
    }
    rc = make(path, S_IFLNK | 0777, uid, gid, in, &ino, &dir, name);
    if (rc < 0) {
        return rc;
    }
    memcpy(in + 40, target, len);
    set_isize(in, len);
    iwrite(ino, in);
    return dir_add(dir, name, ino, 7);
}

int op_readlink(const char *path, char *buf, size_t size)
{
    uint8_t in[ISIZE], blk[BS];
    uint32_t ino;
    size_t len;
    int rc = resolve(path, &ino);

    if (rc < 0) {
        return rc;
    }
    iread(ino, in);
    len = isize(in);
    if (len > size - 1) {
        len = size - 1;
    }
    if (r32(in, 32) & EXTENTS_FL) {
        bread(bmap(in, 0), blk);
        memcpy(buf, blk, len);
    } else {
        memcpy(buf, in + 40, len);
    }
    buf[len] = '\0';
    return 0;
}

int op_unlink(const char *path)
{
    uint8_t in[ISIZE];
    uint32_t ino, dir;
    char name[256];
    int rc = resolve_parent(path, &dir, name);

    if (rc < 0) {
        return rc;
    }
    ino = dir_lookup(dir, name);
    if (!ino) {
        return -ENOENT;
    }

    dir_remove(dir, name);
    iread(ino, in);
    w16(in, 26, r16(in, 26) - 1);
    if (r16(in, 26) == 0) {
        drop_inode(ino, in);
        return 0;
    }

    touch(in, CTIME);
    return iwrite(ino, in);
}

static int count_cb(const char *name, uint32_t ino, void *arg)
{
    (void)ino;
    if (strcmp(name, ".") != 0 && strcmp(name, "..") != 0) {
        (*(int *)arg)++;
    }
    return 0;
}

int op_rmdir(const char *path)
{
    uint8_t in[ISIZE];
    uint32_t ino, dir;
    char name[256];
    int entries = 0;
    int rc = resolve_parent(path, &dir, name);

    if (rc < 0) {
        return rc;
    }
    ino = dir_lookup(dir, name);
    if (!ino) {
        return -ENOENT;
    }

    iread(ino, in);
    if (!S_ISDIR(r16(in, 0))) {
        return -ENOTDIR;
    }
    dir_iter(ino, count_cb, &entries);
    if (entries > 0) {
        return -ENOTEMPTY;
    }

    dir_remove(dir, name);
    drop_inode(ino, in);
    add_links(dir, -1);
    return 0;
}

int op_rename(const char *from, const char *to)
{
    uint8_t in[ISIZE];
    uint32_t ino, old, fdir, tdir;
    char fname[256], tname[256];
    int rc = resolve_parent(from, &fdir, fname);

    if (rc < 0) {
        return rc;
    }
    rc = resolve_parent(to, &tdir, tname);
    if (rc < 0) {
        return rc;
    }

    ino = dir_lookup(fdir, fname);
    if (!ino) {
        return -ENOENT;
    }
    old = dir_lookup(tdir, tname);
    if (old == ino) {
        return 0;
    }

    iread(ino, in);
    /* remove existing target if there is one */
    if (old) {
        if (S_ISDIR(r16(in, 0))) {
            rc = op_rmdir(to);
        } else {
            rc = op_unlink(to);
        }
        if (rc < 0) {
            return rc;
        }
    }

    /* link new path and unlink old one */
    rc = dir_add(tdir, tname, ino, file_type(r16(in, 0)));
    if (rc < 0) {
        return rc;
    }
    dir_remove(fdir, fname);

    // fix the .. entry if directory moved to another parent
    if (S_ISDIR(r16(in, 0)) && fdir != tdir) {
        dir_set_parent(ino, tdir);
        add_links(fdir, -1);
        add_links(tdir, 1);
    }
    return 0;
}

int op_link(const char *from, const char *to)
{
    uint8_t in[ISIZE];
    uint32_t ino, dir;
    char name[256];
    int rc = resolve(from, &ino);

    if (rc < 0) {
        return rc;
    }
    rc = resolve_parent(to, &dir, name);
    if (rc < 0) {
        return rc;
    }
    iread(ino, in);
    rc = dir_add(dir, name, ino, file_type(r16(in, 0)));
    if (rc < 0) {
        return rc;
    }
    add_links(ino, 1);
    return 0;
}

int op_chmod(const char *path, mode_t mode)
{
    uint8_t in[ISIZE];
    uint32_t ino;
    int rc = resolve(path, &ino);

    if (rc < 0) {
        return rc;
    }
    iread(ino, in);
    w16(in, 0, (r16(in, 0) & 0xF000) | (mode & 07777));
    touch(in, CTIME);
    return iwrite(ino, in);
}

int op_chown(const char *path, uid_t uid, gid_t gid)
{
    uint8_t in[ISIZE];
    uint32_t ino;
    int rc = resolve(path, &ino);

    if (rc < 0) {
        return rc;
    }
    iread(ino, in);
    if (uid != (uid_t)-1) {
        w16(in, 2, uid & 0xFFFF);
        w16(in, 120, uid >> 16);
    }
    if (gid != (gid_t)-1) {
        w16(in, 24, gid & 0xFFFF);
        w16(in, 122, gid >> 16);
    }
    touch(in, CTIME);
    return iwrite(ino, in);
}

int op_utimens(const char *path, const struct timespec ts[2])
{
    uint8_t in[ISIZE];
    uint32_t ino;
    int rc = resolve(path, &ino);

    if (rc < 0) {
        return rc;
    }
    iread(ino, in);
    for (int i = 0; i < 2; i++) {
        int which;
        if (i == 0) {
            which = ATIME;
        } else {
            which = MTIME;
        }
        if (ts[i].tv_nsec == UTIME_OMIT) {
            continue;
        }
        if (ts[i].tv_nsec == UTIME_NOW) {
            touch(in, which);
        } else {
            set_times(in, which, ts[i]);
        }
    }
    touch(in, CTIME);
    return iwrite(ino, in);
}
