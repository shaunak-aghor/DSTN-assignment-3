/*
 * Changing extent trees: insert (with merge, grow and split) and remove from a
 * logical block (truncate). Presentation 1.3. Trees have depth 0 or 1.
 *
 * A node is a header (12 bytes) followed by 12-byte entries. In a leaf (depth 0)
 * an entry is an extent (ee_block, ee_len, ee_start); in an index node (depth 1)
 * it is an index (ei_block, ei_leaf). The root node is i_block (max 4 entries);
 * a tree block holds max 340 entries and ends with a 4-byte checksum.
 */
#include "extent.h"
#include "alloc.h"
#include "bcache.h"
#include "blockdev.h"
#include "byteorder.h"
#include "csum.h"
#include "ext4_disk.h"
#include "fs.h"
#include "inode.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>

#define NODE_HEADER_SIZE 12u
#define NODE_ENTRY_SIZE 12u

/* One extent in host byte order; len is the real length (unwritten flag apart). */
struct ext_rec {
    uint32_t lblk;
    uint32_t len;
    uint64_t pblk;
    bool unwritten;
};

/* ---------------------------------------------------------------- node fields */

static uint16_t node_entries(const uint8_t *node)
{
    return le16_at(node + 2);
}

static void node_set_entries(uint8_t *node, uint16_t n)
{
    set_le16(node + 2, n);
}

static uint16_t node_max(const uint8_t *node)
{
    return le16_at(node + 4);
}

static uint16_t node_depth(const uint8_t *node)
{
    return le16_at(node + 6);
}

static void node_init(uint8_t *node, uint16_t max, uint16_t depth)
{
    memset(node, 0, NODE_HEADER_SIZE);
    set_le16(node, (uint16_t)EXT4_EXTENT_MAGIC);
    set_le16(node + 4, max);
    set_le16(node + 6, depth);
}

static uint8_t *node_entry(uint8_t *node, uint32_t i)
{
    return node + NODE_HEADER_SIZE + NODE_ENTRY_SIZE * i;
}

static struct ext_rec ext_get(uint8_t *node, uint32_t i)
{
    uint8_t *e = node_entry(node, i);
    struct ext_rec r;
    uint64_t start_hi = le16_at(e + 6);
    uint64_t start_lo = le32_at(e + 8);

    r.lblk = le32_at(e);
    r.len = le16_at(e + 4);
    r.pblk = (start_hi << 32) | start_lo;
    r.unwritten = false;

    /* ee_len above 32768 marks an unwritten extent of ee_len - 32768 blocks (1.3). */
    if (r.len > EXT_MAX_LEN) {
        r.len = r.len - EXT_MAX_LEN;
        r.unwritten = true;
    }
    return r;
}

static void ext_put(uint8_t *node, uint32_t i, struct ext_rec r)
{
    uint8_t *e = node_entry(node, i);

    uint32_t stored_len = r.len;

    if (r.unwritten) {
        stored_len = r.len + EXT_MAX_LEN;
    }
    set_le32(e, r.lblk);
    set_le16(e + 4, (uint16_t)stored_len);
    set_le16(e + 6, (uint16_t)((r.pblk >> 32) & 0xFFFFu));
    set_le32(e + 8, (uint32_t)(r.pblk & 0xFFFFFFFFu));
}

static uint32_t idx_lblk(uint8_t *node, uint32_t i)
{
    return le32_at(node_entry(node, i));
}

static uint64_t idx_leaf(uint8_t *node, uint32_t i)
{
    uint8_t *e = node_entry(node, i);
    uint64_t lo = le32_at(e + 4);
    uint64_t hi = le16_at(e + 8);

    return (hi << 32) | lo;
}

static void idx_put(uint8_t *node, uint32_t i, uint32_t lblk, uint64_t leaf)
{
    uint8_t *e = node_entry(node, i);

    set_le32(e, lblk);
    set_le32(e + 4, (uint32_t)(leaf & 0xFFFFFFFFu));
    set_le16(e + 8, (uint16_t)((leaf >> 32) & 0xFFFFu));
    set_le16(e + 10, 0u);
}

/* Shift entries [from, count) one place to the right, to make room at from. */
static void node_open_gap(uint8_t *node, uint32_t from, uint32_t count)
{
    uint8_t *src = node_entry(node, from);
    size_t bytes = (size_t)(count - from) * NODE_ENTRY_SIZE;

    memmove(src + NODE_ENTRY_SIZE, src, bytes);
}

/* Remove entry i by shifting the later entries one place to the left. */
static void node_remove_entry(uint8_t *node, uint32_t i)
{
    uint32_t count = node_entries(node);
    uint8_t *dst = node_entry(node, i);
    size_t bytes = (size_t)(count - i - 1u) * NODE_ENTRY_SIZE;

    memmove(dst, dst + NODE_ENTRY_SIZE, bytes);
    node_set_entries(node, (uint16_t)(count - 1u));
}

/* ---------------------------------------------------------------- tree blocks */

static uint32_t inode_seed(const struct fs *fs, uint32_t ino, const struct ext4_inode *inode)
{
    if (!fs->has_csum) {
        return 0;
    }
    return csum_inode_seed(fs->fs_seed, ino, le32(inode->i_generation));
}

static int read_tree_block(struct fs *fs, uint32_t seed, uint64_t blk, uint8_t *buf)
{
    int rc = bc_read(fs, blk, buf);

    if (rc < 0) {
        return rc;
    }
    if (le16_at(buf) != EXT4_EXTENT_MAGIC || node_depth(buf) != 0u ||
        node_max(buf) > EXT_BLOCK_MAX || node_entries(buf) > node_max(buf)) {
        LOG_ERR("extent: corrupt leaf block %llu", (unsigned long long)blk);
        return -EIO;
    }
    if (fs->has_csum && !csum_extblk_verify(seed, buf, fs->block_size)) {
        LOG_ERR("extent: checksum mismatch in block %llu", (unsigned long long)blk);
        return -EIO;
    }
    return 0;
}

static int write_tree_block(struct fs *fs, uint32_t seed, uint64_t blk, uint8_t *buf)
{
    if (fs->has_csum) {
        int rc = csum_extblk_set(seed, buf, fs->block_size);

        if (rc < 0) {
            return rc;
        }
    }
    return bc_write(fs, blk, buf);
}

/* Free one tree block after a failed step; a failure here is only logged. */
static void release_block(struct fs *fs, uint64_t blk)
{
    int rc = bfree(fs, blk, 1u);

    if (rc < 0) {
        LOG_ERR("extent: could not free block %llu after an error: %d",
                (unsigned long long)blk, rc);
    }
}

/*
 * The root in i_block must be a valid depth 0 or 1 node: magic, eh_max at most 4,
 * eh_entries at most eh_max, and an index root with at least one child.
 */
static int check_root(uint32_t ino, uint8_t *root)
{
    uint16_t max = node_max(root);
    uint16_t entries = node_entries(root);
    uint16_t depth = node_depth(root);

    if (le16_at(root) != EXT4_EXTENT_MAGIC || depth > 1u || max > EXT_ROOT_MAX ||
        entries > max || (depth == 1u && entries == 0u)) {
        LOG_ERR("extent: inode %u has no valid depth 0/1 tree", ino);
        return -EIO;
    }
    return 0;
}

/* ---------------------------------------------------------------- insert */

/*
 * Insert r into a leaf node with room for max entries (presentation 1.3):
 * case 1 merges with the previous extent, case 2 inserts in sorted position.
 * Returns 0, -ENOSPC when the node is full (case 3), or -EEXIST on overlap.
 */
static int leaf_insert(uint8_t *node, uint32_t max, struct ext_rec r)
{
    uint32_t count = node_entries(node);
    uint32_t pos = 0;
    uint64_t new_end = (uint64_t)r.lblk + r.len;

    /* pos = number of extents that start before r. */
    while (pos < count && ext_get(node, pos).lblk < r.lblk) {
        pos++;
    }

    /* Overlaps with the next and the previous extent are checked before any merge. */
    if (pos < count && new_end > ext_get(node, pos).lblk) {
        return -EEXIST;
    }
    if (pos > 0u) {
        struct ext_rec prev = ext_get(node, pos - 1u);
        uint64_t prev_end = (uint64_t)prev.lblk + prev.len;

        if (prev_end > r.lblk) {
            return -EEXIST;
        }
        /* Case 1: the new extent continues the previous one logically and physically. */
        if (!prev.unwritten && prev_end == r.lblk && prev.pblk + prev.len == r.pblk &&
            prev.len + r.len <= EXT_MAX_LEN) {
            prev.len = prev.len + r.len;
            ext_put(node, pos - 1u, prev);
            return 0;
        }
    }

    /* Case 3: no room; the caller grows or splits the tree. */
    if (count >= max) {
        return -ENOSPC;
    }

    /* Case 2: shift the later entries right and insert. */
    node_open_gap(node, pos, count);
    ext_put(node, pos, r);
    node_set_entries(node, (uint16_t)(count + 1u));
    return 0;
}

/*
 * Root full at depth 0: move its extents into a new leaf block N and make the
 * root an index with one entry pointing to N (presentation 1.3, "Growing in depth").
 */
static int grow_depth(struct fs *fs, uint32_t seed, struct ext4_inode *inode, uint64_t goal)
{
    uint8_t *root = (uint8_t *)inode->i_block;
    uint16_t count = node_entries(root);
    uint32_t first_lblk = ext_get(root, 0).lblk;
    uint8_t *leaf = NULL;
    uint64_t n = 0;
    uint32_t got = 0;
    int rc = 0;

    rc = balloc(fs, goal, 1u, &n, &got);
    if (rc < 0) {
        return rc;
    }

    leaf = calloc(1, fs->block_size);
    if (leaf == NULL) {
        release_block(fs, n);
        return -ENOMEM;
    }

    /* Copy all root entries into N: depth 0, eh_max 340. */
    node_init(leaf, (uint16_t)EXT_BLOCK_MAX, 0u);
    memcpy(node_entry(leaf, 0), node_entry(root, 0), (size_t)count * NODE_ENTRY_SIZE);
    node_set_entries(leaf, count);

    /* Write N first, then change the root (the caller writes the inode). */
    rc = write_tree_block(fs, seed, n, leaf);
    free(leaf);
    if (rc < 0) {
        release_block(fs, n);
        return rc;
    }

    node_init(root, (uint16_t)EXT_ROOT_MAX, 1u);
    idx_put(root, 0, first_lblk, n);
    node_set_entries(root, 1u);
    inode_add_blocks(fs, inode, 1);
    return 0;
}

/* Index of the child that covers lblk: the last index with ei_block <= lblk, else 0. */
static uint32_t choose_child(uint8_t *root, uint32_t lblk)
{
    uint32_t count = node_entries(root);
    uint32_t k = 0;
    uint32_t i = 0;

    for (i = 0; i < count; i++) {
        if (idx_lblk(root, i) <= lblk) {
            k = i;
        }
    }
    return k;
}

/* Insert an index entry (lblk -> leaf) into the root in sorted position. */
static void root_insert_index(uint8_t *root, uint32_t lblk, uint64_t leaf)
{
    uint32_t count = node_entries(root);
    uint32_t pos = 0;

    while (pos < count && idx_lblk(root, pos) < lblk) {
        pos++;
    }
    node_open_gap(root, pos, count);
    idx_put(root, pos, lblk, leaf);
    node_set_entries(root, (uint16_t)(count + 1u));
}

/*
 * Leaf k is full: move its upper half into a new leaf block (presentation 1.3).
 * The halves are taken from the leaf's actual entry count (170 + 170 for a full
 * 4 KiB leaf).
 */
static int split_leaf(struct fs *fs, uint32_t seed, struct ext4_inode *inode, uint32_t k,
                      uint8_t *leaf)
{
    uint8_t *root = (uint8_t *)inode->i_block;
    uint64_t leaf_blk = idx_leaf(root, k);
    uint32_t entries = node_entries(leaf);
    uint32_t half = entries / 2u;
    uint32_t upper_count = entries - half;
    uint8_t *upper = NULL;
    uint64_t n = 0;
    uint32_t got = 0;
    int rc = 0;

    /* Only a full 340-entry leaf is split (insert_depth1 raises a smaller eh_max). */
    if (entries < 2u) {
        LOG_ERR("extent: leaf block %llu cannot be split", (unsigned long long)leaf_blk);
        return -EIO;
    }

    /* A fifth index would need depth 2, which is outside our scope. */
    if (node_entries(root) >= EXT_ROOT_MAX) {
        LOG_ERR("extent: tree is full (depth 2 is not supported)");
        return -ENOSPC;
    }

    rc = balloc(fs, leaf_blk + 1u, 1u, &n, &got);
    if (rc < 0) {
        return rc;
    }
    upper = calloc(1, fs->block_size);
    if (upper == NULL) {
        release_block(fs, n);
        return -ENOMEM;
    }

    node_init(upper, (uint16_t)EXT_BLOCK_MAX, 0u);
    memcpy(node_entry(upper, 0), node_entry(leaf, half), (size_t)upper_count * NODE_ENTRY_SIZE);
    node_set_entries(upper, (uint16_t)upper_count);
    node_set_entries(leaf, (uint16_t)half);

    rc = write_tree_block(fs, seed, n, upper);
    if (rc == 0) {
        rc = write_tree_block(fs, seed, leaf_blk, leaf);
    }
    if (rc < 0) {
        /* No index points to the new block yet: give it back. */
        release_block(fs, n);
        free(upper);
        return rc;
    }
    root_insert_index(root, ext_get(upper, 0).lblk, n);
    inode_add_blocks(fs, inode, 1);
    free(upper);
    return 0;
}

/* Insert r into the depth-1 tree of inode. */
static int insert_depth1(struct fs *fs, uint32_t seed, struct ext4_inode *inode,
                         struct ext_rec r)
{
    uint8_t *root = (uint8_t *)inode->i_block;
    uint8_t *leaf = NULL;
    uint32_t k = 0;
    uint64_t leaf_blk = 0;
    int rc = 0;

    leaf = malloc(fs->block_size);
    if (leaf == NULL) {
        return -ENOMEM;
    }

    k = choose_child(root, r.lblk);
    leaf_blk = idx_leaf(root, k);

    /* The new extent must end before the next leaf's range starts. */
    if (k + 1u < node_entries(root) &&
        (uint64_t)r.lblk + r.len > idx_lblk(root, k + 1u)) {
        free(leaf);
        return -EEXIST;
    }
    rc = read_tree_block(fs, seed, leaf_blk, leaf);
    if (rc == 0) {
        /* The node's own eh_max is the limit (it is at most 340, checked on read). */
        rc = leaf_insert(leaf, node_max(leaf), r);
    }
    if (rc == -ENOSPC && node_max(leaf) < EXT_BLOCK_MAX) {
        /* A leaf from another image with a small eh_max: the block has room for 340. */
        set_le16(leaf + 4, (uint16_t)EXT_BLOCK_MAX);
        rc = leaf_insert(leaf, EXT_BLOCK_MAX, r);
    }
    if (rc == -ENOSPC) {
        rc = split_leaf(fs, seed, inode, k, leaf);
        free(leaf);
        if (rc < 0) {
            return rc;
        }
        /* Retry: the extent now fits in one of the two halves. */
        return insert_depth1(fs, seed, inode, r);
    }
    if (rc == 0) {
        /* An extent before the first index moves the index start down. */
        if (r.lblk < idx_lblk(root, k)) {
            idx_put(root, k, r.lblk, leaf_blk);
        }
        rc = write_tree_block(fs, seed, leaf_blk, leaf);
    }
    free(leaf);
    return rc;
}

void ext_init_root(struct ext4_inode *inode)
{
    uint8_t *root = (uint8_t *)inode->i_block;
    uint32_t flags = le32(inode->i_flags);

    memset(inode->i_block, 0, sizeof(inode->i_block));
    node_init(root, (uint16_t)EXT_ROOT_MAX, 0u);
    set_le32(&inode->i_flags, flags | EXT4_EXTENTS_FL);
}

int ext_insert(struct fs *fs, uint32_t ino, struct ext4_inode *inode, uint32_t lblk,
               uint32_t len, uint64_t pblk)
{
    uint8_t *root = (uint8_t *)inode->i_block;
    uint32_t seed = inode_seed(fs, ino, inode);
    struct ext_rec r;
    int rc = 0;

    /* 1..32768 blocks, and the exclusive end must fit in 32 bits. */
    if (len == 0u || len > EXT_MAX_LEN || (uint64_t)lblk + len > 0x100000000ull) {
        return -EINVAL;
    }
    rc = check_root(ino, root);
    if (rc < 0) {
        return rc;
    }

    r.lblk = lblk;
    r.len = len;
    r.pblk = pblk;
    r.unwritten = false;

    if (node_depth(root) == 0u) {
        rc = leaf_insert(root, node_max(root), r);
        if (rc == -ENOSPC) {
            /* Root is full: grow to depth 1, with the new leaf near the data. */
            rc = grow_depth(fs, seed, inode, pblk);
            if (rc == 0) {
                rc = insert_depth1(fs, seed, inode, r);
            }
        }
    } else {
        rc = insert_depth1(fs, seed, inode, r);
    }
    if (rc < 0) {
        return rc;
    }

    /* i_blocks counts every block the inode owns: data and tree blocks (1.3). */
    inode_add_blocks(fs, inode, (int64_t)len);
    return 0;
}

/* ---------------------------------------------------------------- remove */

/*
 * Remove the mappings at or after keep from one leaf node, last extent first,
 * and free their data blocks. Returns 0 or a negative errno.
 */
static int leaf_remove_from(struct fs *fs, uint8_t *node, uint32_t keep)
{
    uint32_t i = node_entries(node);
    int rc = 0;

    while (i > 0u) {
        struct ext_rec e = ext_get(node, i - 1u);
        uint64_t end = (uint64_t)e.lblk + e.len;

        if (e.lblk >= keep) {
            /* Fully removed. */
            rc = bfree(fs, e.pblk, e.len);
            if (rc < 0) {
                return rc;
            }
            node_remove_entry(node, i - 1u);
        } else if (end > keep) {
            /* Partly removed: free the tail and shorten the extent. */
            uint32_t cut = (uint32_t)(end - keep);

            rc = bfree(fs, e.pblk + e.len - cut, cut);
            if (rc < 0) {
                return rc;
            }
            e.len = e.len - cut;
            ext_put(node, i - 1u, e);
        }
        i--;
    }
    return 0;
}

/* Blocks mapped by the extents of one leaf node. */
static uint64_t leaf_block_count(uint8_t *node)
{
    uint32_t count = node_entries(node);
    uint64_t total = 0;
    uint32_t i = 0;

    for (i = 0; i < count; i++) {
        total = total + ext_get(node, i).len;
    }
    return total;
}

/*
 * Depth 1 with at most 4 extents left in all leaves together: move them back into
 * the root (depth 0) and free the leaf blocks (presentation 1.3, truncate).
 */
static int shrink_to_depth0(struct fs *fs, uint32_t seed, struct ext4_inode *inode)
{
    uint8_t *root = (uint8_t *)inode->i_block;
    uint8_t new_root[sizeof(inode->i_block)];
    uint64_t leaves[EXT_ROOT_MAX];
    uint32_t nleaves = node_entries(root);
    uint32_t total = 0;
    uint8_t *leaf = NULL;
    uint32_t k = 0;
    int rc = 0;

    leaf = malloc(fs->block_size);
    if (leaf == NULL) {
        return -ENOMEM;
    }

    /* Collect the extents of every leaf, in order, while they fit in the root. */
    memset(new_root, 0, sizeof(new_root));
    node_init(new_root, (uint16_t)EXT_ROOT_MAX, 0u);
    for (k = 0; k < nleaves && rc == 0; k++) {
        uint32_t count = 0;

        leaves[k] = idx_leaf(root, k);
        rc = read_tree_block(fs, seed, leaves[k], leaf);
        if (rc < 0) {
            break;
        }
        count = node_entries(leaf);
        if (total + count > EXT_ROOT_MAX) {
            free(leaf);
            return 0;
        }
        memcpy(node_entry(new_root, total), node_entry(leaf, 0),
               (size_t)count * NODE_ENTRY_SIZE);
        total = total + count;
    }
    free(leaf);
    if (rc < 0) {
        return rc;
    }

    /* Free the leaves first; only then does the root stop pointing to them. */
    for (k = 0; k < nleaves; k++) {
        rc = bfree(fs, leaves[k], 1u);
        if (rc < 0) {
            return rc;
        }
    }
    node_set_entries(new_root, (uint16_t)total);
    memcpy(root, new_root, sizeof(new_root));
    inode_add_blocks(fs, inode, -(int64_t)nleaves);
    return 0;
}

/* Truncate a depth-1 tree: process the leaves last first, free empty ones. */
static int remove_depth1(struct fs *fs, uint32_t seed, struct ext4_inode *inode, uint32_t keep)
{
    uint8_t *root = (uint8_t *)inode->i_block;
    uint8_t *leaf = NULL;
    uint32_t k = node_entries(root);
    int rc = 0;

    leaf = malloc(fs->block_size);
    if (leaf == NULL) {
        return -ENOMEM;
    }

    while (k > 0u && rc == 0) {
        uint64_t leaf_blk = idx_leaf(root, k - 1u);

        rc = read_tree_block(fs, seed, leaf_blk, leaf);
        if (rc == 0) {
            uint64_t before = leaf_block_count(leaf);

            rc = leaf_remove_from(fs, leaf, keep);
            inode_add_blocks(fs, inode, -(int64_t)(before - leaf_block_count(leaf)));
        }
        if (rc == 0 && node_entries(leaf) == 0u) {
            /* Free every leaf block that became empty; then drop its index entry. */
            rc = bfree(fs, leaf_blk, 1u);
            if (rc == 0) {
                node_remove_entry(root, k - 1u);
                inode_add_blocks(fs, inode, -1);
            }
        } else if (rc == 0) {
            rc = write_tree_block(fs, seed, leaf_blk, leaf);
        }
        k--;
    }
    free(leaf);
    if (rc < 0) {
        return rc;
    }

    /* No leaf left: an empty depth-0 root. */
    if (node_entries(root) == 0u) {
        node_init(root, (uint16_t)EXT_ROOT_MAX, 0u);
        return 0;
    }
    return shrink_to_depth0(fs, seed, inode);
}

int ext_remove_from(struct fs *fs, uint32_t ino, struct ext4_inode *inode, uint32_t keep)
{
    uint8_t *root = (uint8_t *)inode->i_block;
    uint32_t seed = inode_seed(fs, ino, inode);
    uint64_t before = 0;
    int rc = 0;

    rc = check_root(ino, root);
    if (rc < 0) {
        return rc;
    }

    if (node_depth(root) == 0u) {
        before = leaf_block_count(root);
        rc = leaf_remove_from(fs, root, keep);
        inode_add_blocks(fs, inode, -(int64_t)(before - leaf_block_count(root)));
        return rc;
    }
    return remove_depth1(fs, seed, inode, keep);
}
