#include "namei.h"
#include "blockdev.h"
#include "dir.h"
#include "ext4_disk.h"
#include "fs.h"
#include "inode.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>

/*
 * Copy the next component of path, starting at *pos, into name.
 * Skips repeated '/' characters. Sets *pos after the component.
 * Returns the component length, 0 at the end of the path, or -ENAMETOOLONG.
 */
static int next_component(const char *path, size_t *pos, char *name)
{
    size_t i = *pos;
    size_t len = 0;

    while (path[i] == '/') {
        i++;
    }

    while (path[i] != '\0' && path[i] != '/') {
        if (len >= NAMEI_NAME_MAX) {
            return -ENAMETOOLONG;
        }
        name[len] = path[i];
        len++;
        i++;
    }
    name[len] = '\0';

    *pos = i;
    return (int)len;
}

/* Return true if only '/' characters follow position pos. */
static bool at_end(const char *path, size_t pos)
{
    size_t i = pos;

    while (path[i] == '/') {
        i++;
    }
    return path[i] == '\0';
}

/*
 * Return true if path ends with '/' after at least one component, for example
 * "docs/" or "/lnk//". Such a path must name a directory (path_resolution(7)).
 */
bool namei_has_trailing_slash(const char *path)
{
    size_t len = strlen(path);
    size_t i = 0;
    bool has_component = false;

    for (i = 0; i < len; i++) {
        if (path[i] != '/') {
            has_component = true;
        }
    }
    if (len == 0u || !has_component) {
        return false;
    }
    return path[len - 1u] == '/';
}

/*
 * Build target followed by rest into a new buffer. rest is empty or starts with '/',
 * so no separator is added: "/fast" with target "a.txt" gives "a.txt", and "/lnk/x"
 * with target "docs" gives "docs/x".
 * Returns the buffer (to be freed by the caller) or NULL if out of memory.
 */
static char *join_target_and_rest(const char *target, const char *rest)
{
    size_t target_len = strlen(target);
    size_t rest_len = strlen(rest);
    char *joined = malloc(target_len + rest_len + 1u);

    if (joined == NULL) {
        return NULL;
    }

    memcpy(joined, target, target_len);
    memcpy(joined + target_len, rest, rest_len);
    joined[target_len + rest_len] = '\0';
    return joined;
}

/*
 * The recursive part of namei; depth counts the symbolic links followed so far.
 * Search permission is checked by the kernel (FUSE option default_permissions),
 * because this layer does not know the calling user.
 */
static int namei_depth(struct fs *fs, const char *path, uint32_t start, bool follow_last,
                       uint32_t depth, uint32_t *out_ino)
{
    char name[NAMEI_NAME_MAX + 1u];
    char target[BDEV_BLOCK_SIZE];
    struct ext4_inode dir;
    struct ext4_inode node;
    uint32_t cur = 0;
    uint32_t next = 0;
    size_t pos = 0;
    bool last = false;
    bool follow = false;
    bool must_be_dir = namei_has_trailing_slash(path);
    char *joined = NULL;
    int len = 0;
    int rc = 0;

    if (depth > NAMEI_MAX_SYMLINKS) {
        return -ELOOP;
    }

    /* An absolute path starts at the root, a relative path at start. */
    if (path[0] == '/') {
        cur = EXT4_ROOT_INO;
    } else {
        cur = start;
    }

    while (true) {
        len = next_component(path, &pos, name);
        if (len < 0) {
            return len;
        }
        if (len == 0) {
            break;
        }

        /* Every component is looked up in cur, so cur must be a directory. */
        rc = inode_read(fs, cur, &dir);
        if (rc < 0) {
            return rc;
        }
        if (!inode_is_dir(&dir)) {
            return -ENOTDIR;
        }

        /* "." stays in the same directory; ".." is a normal entry on disk. */
        if (strcmp(name, ".") == 0) {
            continue;
        }

        rc = dir_lookup(fs, cur, name, &next);
        if (rc < 0) {
            return rc;
        }

        rc = inode_read(fs, next, &node);
        if (rc < 0) {
            return rc;
        }

        /* A link in the middle is always followed; the last one if asked, or if a
         * trailing '/' requires a directory. */
        last = at_end(path, pos);
        follow = !last || follow_last || must_be_dir;
        if (inode_is_symlink(&node) && follow) {
            rc = do_readlink(fs, next, target, sizeof(target));
            if (rc < 0) {
                return rc;
            }

            /* Resolve "target/rest"; a relative target starts in the link's directory. */
            joined = join_target_and_rest(target, path + pos);
            if (joined == NULL) {
                return -ENOMEM;
            }
            rc = namei_depth(fs, joined, cur, follow_last, depth + 1u, out_ino);
            free(joined);
            return rc;
        }

        cur = next;
    }

    /* "a.txt/" names a directory only if a.txt is one. */
    if (must_be_dir) {
        rc = inode_read(fs, cur, &node);
        if (rc < 0) {
            return rc;
        }
        if (!inode_is_dir(&node)) {
            return -ENOTDIR;
        }
    }

    *out_ino = cur;
    return 0;
}

int namei(struct fs *fs, const char *path, uint32_t start, bool follow_last,
          uint32_t *out_ino)
{
    /* An empty pathname does not name anything (path_resolution(7)). */
    if (path[0] == '\0') {
        return -ENOENT;
    }
    return namei_depth(fs, path, start, follow_last, 0u, out_ino);
}

int namei_parent(struct fs *fs, const char *path, uint32_t *dir_ino, char *name)
{
    size_t end = strlen(path);
    size_t name_start = 0;
    size_t name_len = 0;
    char *parent = NULL;
    int rc = 0;

    /* Ignore trailing '/' characters: "/a/b/" names "b". */
    while (end > 0u && path[end - 1u] == '/') {
        end--;
    }
    if (end == 0u) {
        return -EINVAL;
    }

    name_start = end;
    while (name_start > 0u && path[name_start - 1u] != '/') {
        name_start--;
    }

    name_len = end - name_start;
    if (name_len > NAMEI_NAME_MAX) {
        return -ENAMETOOLONG;
    }
    if ((name_len == 1u && path[name_start] == '.') ||
        (name_len == 2u && path[name_start] == '.' && path[name_start + 1u] == '.')) {
        return -EINVAL;
    }

    /* The parent is everything before the last component; "" means the root here. */
    parent = malloc(name_start + 2u);
    if (parent == NULL) {
        return -ENOMEM;
    }
    memcpy(parent, path, name_start);
    parent[name_start] = '\0';
    if (name_start == 0u) {
        parent[0] = '/';
        parent[1] = '\0';
    }

    rc = namei(fs, parent, EXT4_ROOT_INO, true, dir_ino);
    free(parent);
    if (rc < 0) {
        return rc;
    }

    memcpy(name, path + name_start, name_len);
    name[name_len] = '\0';
    return 0;
}
