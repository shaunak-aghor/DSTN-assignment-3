#include <stdlib.h>

#include "dir.h"
#include "disk.h"
#include "journal.h"

// ext4 dir entry offsets: inode(0) rec_len(4) name_len(6) file_type(7) name(8)

/* entry size aligned to 4 bytes */
static uint32_t entry_size(uint32_t len)
{
    return (8 + len + 3) & ~3u;
}

static void put_entry(uint8_t *e, uint32_t ino, uint32_t rec, const char *name, int type)
{
    uint32_t len = strlen(name);

    w32(e, 0, ino);
    w16(e, 4, rec);
    e[6] = (uint8_t)len;
    e[7] = (uint8_t)type;
    memcpy(e + 8, name, len);
}

// write 12-byte dir block checkusm tail and flush
static int dir_write(uint32_t dir, uint32_t blk, uint8_t *buf)
{
    uint8_t in[ISIZE];

    iread(dir, in);
    memset(buf + BS - 12, 0, 12);
    w16(buf, BS - 8, 12);
    buf[BS - 5] = 0xDE;
    w32(buf, BS - 4, crc32c(inode_seed(dir, in), buf, BS - 12));
    return mwrite(blk, buf);
}

// iterate all entries in dir until cb returns nonzero
int dir_iter(uint32_t dir, dir_cb cb, void *arg)
{
    uint8_t in[ISIZE], buf[BS];
    char name[256];

    iread(dir, in);
    for (uint32_t b = 0; b < isize(in) / BS; b++) {
        mread(bmap(in, b), buf);
        for (uint32_t off = 0; off < BS - 12; off += r16(buf, off + 4)) {
            uint8_t *e = buf + off;
            if (r16(e, 4) < 8) {
                return -EIO;
            }
            if (r32(e, 0) == 0) {
                continue;
            }
            memcpy(name, e + 8, e[6]);
            name[e[6]] = '\0';
            int rc = cb(name, r32(e, 0), arg);
            if (rc) {
                return rc;
            }
        }
    }
    return 0;
}

struct find {
    const char *name;
    uint32_t ino;
};

static int find_cb(const char *name, uint32_t ino, void *arg)
{
    struct find *f = arg;

    if (strcmp(name, f->name) != 0) {
        return 0;
    }
    f->ino = ino;
    return 1;
}

// find inode for name in dir (0 if missing)
uint32_t dir_lookup(uint32_t dir, const char *name)
{
    struct find f = {name, 0};

    dir_iter(dir, find_cb, &f);
    return f.ino;
}

// add dir entry by splitting slack space or adding new block
int dir_add(uint32_t dir, const char *name, uint32_t ino, int type)
{
    uint8_t in[ISIZE], buf[BS];
    uint32_t need = entry_size(strlen(name));
    uint32_t nb, p;

    iread(dir, in);
    nb = isize(in) / BS;

    for (uint32_t b = 0; b < nb; b++) {
        p = bmap(in, b);
        mread(p, buf);

        for (uint32_t off = 0; off < BS - 12; off += r16(buf, off + 4)) {
            uint8_t *e = buf + off;
            uint32_t rec = r16(e, 4);
            uint32_t used = 0;

            if (r32(e, 0) != 0) {
                used = entry_size(e[6]);
            }
            if (rec - used < need) {
                continue;
            }
            if (used) {
                w16(e, 4, used);
                e += used;
            }
            put_entry(e, ino, rec - used, name, type);
            return dir_write(dir, p, buf);
        }
    }

    p = balloc(bmap(in, nb - 1));
    if (!p) {
        return -ENOSPC;
    }
    if (ext_add(dir, in, nb, p) < 0) {
        return -EFBIG;
    }

    set_isize(in, (uint64_t)(nb + 1) * BS);
    iwrite(dir, in);

    memset(buf, 0, BS);
    put_entry(buf, ino, BS - 12, name, type);
    return dir_write(dir, p, buf);
}

// delete dir entry and merge space into prev entry (or zero inode)
int dir_remove(uint32_t dir, const char *name)
{
    uint8_t in[ISIZE], buf[BS];
    uint32_t len = strlen(name);

    iread(dir, in);
    for (uint32_t b = 0; b < isize(in) / BS; b++) {
        uint32_t p = bmap(in, b);
        uint8_t *prev = NULL;
        mread(p, buf);
        for (uint32_t off = 0; off < BS - 12; off += r16(buf, off + 4)) {
            uint8_t *e = buf + off;
            if (r32(e, 0) && e[6] == len && memcmp(e + 8, name, len) == 0) {
                if (prev) {
                    w16(prev, 4, r16(prev, 4) + r16(e, 4));
                } else {
                    w32(e, 0, 0);
                }
                return dir_write(dir, p, buf);
            }
            prev = e;
        }
    }
    return -ENOENT;
}

// init first block of new dir with . and ..
int dir_init(uint32_t dir, uint32_t parent)
{
    uint8_t in[ISIZE], buf[BS];
    uint32_t p;

    iread(dir, in);
    p = balloc(((dir - 1) / F.ipg) * F.bpg);
    if (!p) {
        return -ENOSPC;
    }

    ext_add(dir, in, 0, p);
    set_isize(in, BS);
    iwrite(dir, in);

    memset(buf, 0, BS);
    put_entry(buf, dir, 12, ".", 2);
    put_entry(buf + 12, parent, BS - 24, "..", 2);
    return dir_write(dir, p, buf);
}

// update the .. pointer in dir
int dir_set_parent(uint32_t dir, uint32_t parent)
{
    uint8_t in[ISIZE], buf[BS];
    uint32_t p;

    iread(dir, in);
    p = bmap(in, 0);
    mread(p, buf);
    w32(buf, 12, parent);
    return dir_write(dir, p, buf);
}

/* resolve full path to inode */
int resolve(const char *path, uint32_t *ino)
{
    char buf[4096];
    char *save = NULL;
    uint32_t cur = ROOT_INO;

    strncpy(buf, path, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    for (char *t = strtok_r(buf, "/", &save); t; t = strtok_r(NULL, "/", &save)) {
        cur = dir_lookup(cur, t);
        if (!cur) {
            return -ENOENT;
        }
    }
    *ino = cur;
    return 0;
}

// split path into parent dir inode and basename
int resolve_parent(const char *path, uint32_t *dir, char *name)
{
    char buf[4096];
    char *slash;

    strncpy(buf, path, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    slash = strrchr(buf, '/');
    if (!slash || slash[1] == '\0') {
        return -EINVAL;
    }

    strncpy(name, slash + 1, 255);
    name[255] = '\0';

    if (slash == buf) {
        return resolve("/", dir);
    }

    *slash = '\0';
    return resolve(buf, dir);
}
