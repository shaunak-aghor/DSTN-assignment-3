#include "namei.h"
#include "byteorder.h"
#include "dir.h"
#include "ext4_disk.h"
#include "fs.h"
#include "inode.h"
#include "log.h"

#include <time.h>

int do_link(struct fs *fs, const char *existing_path, const char *new_path)
{
    char name[NAMEI_NAME_MAX + 1u];
    struct ext4_inode inode;
    uint32_t ino = 0;
    uint32_t parent = 0;
    uint32_t links = 0;
    uint32_t existing = 0;
    int rc = 0;

    /* The pseudocode of 1.4: namei(existing, follow_last = false). */
    rc = namei(fs, existing_path, EXT4_ROOT_INO, false, &ino);
    if (rc < 0) {
        return rc;
    }
    rc = inode_read(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }
    if (inode_is_dir(&inode)) {
        return -EPERM;
    }
    links = le16(inode.i_links_count);
    if (links >= NAMEI_MAX_LINKS) {
        return -EMLINK;
    }

    rc = namei_parent(fs, new_path, &parent, name);
    if (rc < 0) {
        return rc;
    }
    rc = dir_lookup(fs, parent, name, &existing);
    if (rc == 0) {
        return -EEXIST;
    }
    if (rc != -ENOENT) {
        return rc;
    }
    /* "new/" names a directory, and link never makes one. */
    if (namei_has_trailing_slash(new_path)) {
        return -ENOENT;
    }

    /*
     * Both names are equal: there is no "original" (1.4). The count goes up first, so
     * a failure in between leaves one link too many (fsck fixes it), never too few.
     */
    set_le16(&inode.i_links_count, (uint16_t)(links + 1u));
    set_le32(&inode.i_ctime, (uint32_t)time(NULL));
    rc = inode_write(fs, ino, &inode);
    if (rc < 0) {
        return rc;
    }
    rc = dir_add(fs, parent, name, ino, dir_file_type(le16(inode.i_mode)));
    if (rc < 0) {
        /* Put the count back only if the name really is not there. */
        if (dir_lookup(fs, parent, name, &existing) == -ENOENT) {
            set_le16(&inode.i_links_count, (uint16_t)links);
            inode_write(fs, ino, &inode);
        }
        return rc;
    }
    return 0;
}
