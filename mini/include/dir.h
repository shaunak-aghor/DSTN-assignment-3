#ifndef DIR_H
#define DIR_H

/* Directory entries and path lookup. */

#include "ext4.h"

typedef int (*dir_cb)(const char *name, uint32_t ino, void *arg);
uint32_t dir_lookup(uint32_t dir, const char *name);
int dir_add(uint32_t dir, const char *name, uint32_t ino, int type);
int dir_remove(uint32_t dir, const char *name);
int dir_iter(uint32_t dir, dir_cb cb, void *arg);
int dir_init(uint32_t dir, uint32_t parent);
int dir_set_parent(uint32_t dir, uint32_t parent);
int resolve(const char *path, uint32_t *ino);
int resolve_parent(const char *path, uint32_t *dir, char *name);

#endif
