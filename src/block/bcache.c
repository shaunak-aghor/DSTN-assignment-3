#include "bcache.h"
#include "blockdev.h"
#include "fs.h"
#include "journal.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>

struct bc_entry *bc_list_find(struct bc_list *list, uint64_t blk)
{
    uint32_t i = 0;

    for (i = 0; i < list->count; i++) {
        if (list->items[i].blk == blk) {
            return &list->items[i];
        }
    }
    return NULL;
}

/* Make room for one more entry; returns 0 or -ENOMEM. */
static int bc_list_grow(struct bc_list *list)
{
    uint32_t new_capacity = 0;
    struct bc_entry *items = NULL;

    if (list->count < list->capacity) {
        return 0;
    }
    new_capacity = list->capacity * 2u;
    if (new_capacity == 0u) {
        new_capacity = 16u;
    }
    items = realloc(list->items, (size_t)new_capacity * sizeof(struct bc_entry));
    if (items == NULL) {
        return -ENOMEM;
    }
    list->items = items;
    list->capacity = new_capacity;
    return 0;
}

int bc_list_put(struct bc_list *list, uint64_t blk, const uint8_t *data, uint32_t block_size)
{
    struct bc_entry *entry = bc_list_find(list, blk);
    uint8_t *copy = NULL;
    int rc = 0;

    /* The same block changed again: keep only the last version. */
    if (entry != NULL) {
        memcpy(entry->data, data, block_size);
        return 0;
    }

    rc = bc_list_grow(list);
    if (rc < 0) {
        return rc;
    }
    copy = malloc(block_size);
    if (copy == NULL) {
        return -ENOMEM;
    }
    memcpy(copy, data, block_size);
    list->items[list->count].blk = blk;
    list->items[list->count].data = copy;
    list->count++;
    return 0;
}

void bc_list_clear(struct bc_list *list)
{
    uint32_t i = 0;

    for (i = 0; i < list->count; i++) {
        free(list->items[i].data);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

int bc_read(struct fs *fs, uint64_t blk, void *buf)
{
    struct bc_entry *entry = NULL;

    /* The newest version: running transaction, then checkpoint list, then disk. */
    if (fs->jnl.in_tx) {
        entry = bc_list_find(&fs->jnl.tx, blk);
        if (entry != NULL) {
            memcpy(buf, entry->data, fs->block_size);
            return 0;
        }
    }
    entry = bc_list_find(&fs->jnl.checkpoint, blk);
    if (entry != NULL) {
        memcpy(buf, entry->data, fs->block_size);
        return 0;
    }
    return bdev_read(&fs->dev, blk, buf);
}

int bc_write(struct fs *fs, uint64_t blk, const void *buf)
{
    struct bc_entry *entry = NULL;

    if (fs->readonly) {
        return -EROFS;
    }
    if (fs->jnl.in_tx) {
        return bc_list_put(&fs->jnl.tx, blk, (const uint8_t *)buf, fs->block_size);
    }

    /* No transaction: write home, and keep a waiting copy of the block equal to it. */
    entry = bc_list_find(&fs->jnl.checkpoint, blk);
    if (entry != NULL) {
        memcpy(entry->data, buf, fs->block_size);
    }
    return bdev_write(&fs->dev, blk, buf);
}
