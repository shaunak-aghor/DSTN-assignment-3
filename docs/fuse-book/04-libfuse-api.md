# 4. The libfuse API

libfuse offers two APIs:

- **High-level API** (`fuse.h`, `fuse_main`). Callbacks receive **paths**. libfuse keeps a table
  from kernel nodeids to paths.
- **Low-level API** (`fuse_lowlevel.h`). Callbacks receive **inode numbers**, and the program
  answers `lookup` and reference counting itself.

**We use the high-level API.** It is shorter, and our path layer (`namei`, Section 1.4 of the
presentation) already turns a path into an inode number. Resolving the path again on every call
costs some time, which does not matter here.

## 4.1 The callbacks we implement

All callbacks return `0` (or a byte count) on success and **`-errno`** on failure.

| Callback | Triggered by | What our implementation does | Layer |
|---|---|---|---|
| `init` | mount | Set caching options; mount steps already ran in `main` | — |
| `destroy` | unmount | Checkpoint, write the superblock, close the image | journal, block |
| `getattr(path, stat)` | `stat`, `ls -l`, almost everything | `namei`, read inode, fill `struct stat` | path, metadata |
| `readdir(path, ...)` | `ls` | Walk the dir entries of every directory block | directory |
| `open`, `release` | `open`, last `close` | Check that the inode exists, store its number in `fi->fh` | path |
| `read(path, buf, size, off)` | `read` | Map logical to physical blocks with the extent tree, copy bytes; holes read as zeros | file |
| `write(path, buf, size, off)` | `write` | Allocate blocks, insert extents, write data, update `i_size` | file, allocation |
| `create(path, mode)` | `open(O_CREAT)` | Allocate inode, add dir entry | directory, allocation |
| `mkdir`, `rmdir` | `mkdir`, `rmdir` | New directory with `.` and `..`; remove an empty one | directory |
| `unlink(path)` | `rm` | Remove the entry, decrement `i_links_count`, free if 0 | directory, allocation |
| `rename(from, to, flags)` | `mv` | Add the new entry, remove the old one, fix `..` for directories | directory |
| `link(from, to)` | `ln` | Add an entry, increment `i_links_count` | path |
| `symlink(target, path)`, `readlink` | `ln -s`, `readlink` | Fast symlink (< 60 bytes, in `i_block`) or slow (one data block) | path |
| `truncate(path, size)` | `truncate`, `open(O_TRUNC)` | Remove extents past the size, free blocks | file, allocation |
| `chmod`, `chown`, `utimens` | `chmod`, `chown`, `touch` | Update inode fields | metadata |
| `statfs` | `df` | Free counts from the superblock | metadata |
| `fsync` | `fsync` | Nothing extra: every operation is already committed before it returns | journal |

Every callback that changes metadata runs as **one journal transaction** that is committed before
the callback returns (presentation, Section 2.3).

Callbacks that we do not fill in return `ENOSYS` to the program. Extended attributes
(`getxattr`, ...) are left out on purpose.

## 4.2 Errors

The program sees the errno that we return. Using the right one makes tools like `ls`, `mkdir -p`
and `rm -r` behave correctly.

| errno | When |
|---|---|
| `ENOENT` | A path component does not exist |
| `ENOTDIR` | A non-final path component is not a directory |
| `EISDIR` | `unlink` or `write` on a directory |
| `EEXIST` | `create`, `mkdir`, `link` on an existing name |
| `ENOTEMPTY` | `rmdir` on a directory with entries other than `.` and `..` |
| `ENOSPC` | No free block or inode |
| `ENAMETOOLONG` | Name longer than 255 bytes |
| `EMLINK` | Link count limit reached |
| `ELOOP` | More than 40 symbolic links followed |
| `EIO` | Checksum failure or corrupt structure |
| `EROFS` | Mounted read-only (for example after an unknown `ro_compat` bit) |

## 4.3 Kernel caching

By default the kernel caches attributes and lookups for 1 second, and file contents in the page
cache. Then a request may never reach our code, which hides bugs. In `init` we turn the caches off
during development:

```c
static void *fs_init(struct fuse_conn_info *conn, struct fuse_config *cfg)
{
    cfg->use_ino          = 1;  /* st_ino = our ext4 inode number            */
    cfg->attr_timeout     = 0;  /* do not cache getattr results               */
    cfg->entry_timeout    = 0;  /* do not cache name -> inode lookups         */
    cfg->negative_timeout = 0;  /* do not cache "does not exist"              */
    cfg->direct_io        = 1;  /* every read/write reaches us, no page cache */
    return fs;                  /* available later as fuse_get_context()->private_data */
}
```

With `use_ino = 1`, `ls -i` on the mount shows the real ext4 inode numbers. We can then compare
them directly with `debugfs`.

## 4.4 Passing the image file to the daemon

`fuse_main` understands only FUSE options and the mount point. Our own argument, the image path,
is taken off `argv` before calling it:

```c
int main(int argc, char *argv[])
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s IMAGE MOUNTPOINT [FUSE options]\n", argv[0]);
        return 2;
    }
    struct fs *fs = fs_mount(argv[1]);   /* steps 1-4 of the mount sequence */
    if (fs == NULL)
        return 1;
    argv[1] = argv[0];                   /* drop IMAGE from the argument list */
    return fuse_main(argc - 1, argv + 1, &fs_ops, fs);
}
```

The user data pointer (`fs`, last argument of `fuse_main`) is returned by `init`. Every callback
then reaches it with `fuse_get_context()->private_data`.

## 4.5 Threads

By default libfuse serves requests from several threads at once. Our code has shared state:
bitmaps, the open transaction, the block cache. We avoid locking by **always running with `-s`**
(one thread). This is also what makes "one operation per transaction" simple.
