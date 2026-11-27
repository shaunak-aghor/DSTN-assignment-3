# 3. First mount: hello

This chapter mounts a minimal read-only file system with one file, `hello.txt`. The full source is
[`examples/hello.c`](examples/hello.c). Do this once before writing any ext4 code: it shows the
whole cycle with nothing else in the way.

## 3.1 Install

The kernel module and `fusermount3` are already present on Ubuntu 24.04. The development headers
must be installed once:

```console
$ sudo apt install libfuse3-dev fuse3 pkg-config build-essential gdb valgrind e2fsprogs
$ pkg-config --modversion fuse3
3.14.0
$ pkg-config --cflags --libs fuse3
-I/usr/include/fuse3 -lfuse3 -lpthread
```

## 3.2 The code

A FUSE file system is a table of callbacks passed to `fuse_main`:

```c
#define FUSE_USE_VERSION 31      /* must come before the include */
#include <fuse.h>

static const struct fuse_operations hello_ops = {
    .init    = hello_init,       /* called once after mounting            */
    .getattr = hello_getattr,    /* stat(): type, size, mode of a path    */
    .readdir = hello_readdir,    /* list a directory                      */
    .open    = hello_open,       /* check that the file may be opened     */
    .read    = hello_read,       /* copy file bytes into the kernel buffer */
};

int main(int argc, char *argv[])
{
    return fuse_main(argc, argv, &hello_ops, NULL);
}
```

`fuse_main` parses the command line (mount point and options), mounts, runs the request loop until
unmount, and returns.

Each callback receives a **path** relative to the mount point (`/`, `/hello.txt`) and returns
`0` on success or a **negative errno** on failure:

```c
static int hello_getattr(const char *path, struct stat *st,
                         struct fuse_file_info *fi)
{
    memset(st, 0, sizeof *st);
    if (strcmp(path, "/") == 0) {
        st->st_mode = S_IFDIR | 0755;
        st->st_nlink = 2;
        return 0;
    }
    if (strcmp(path, "/hello.txt") == 0) {
        st->st_mode = S_IFREG | 0444;
        st->st_nlink = 1;
        st->st_size = strlen(msg);
        return 0;
    }
    return -ENOENT;            /* the program sees errno = ENOENT */
}
```

`read` returns the **number of bytes** copied (0 means end of file):

```c
static int hello_read(const char *path, char *buf, size_t size, off_t off,
                      struct fuse_file_info *fi)
{
    size_t len = strlen(msg);
    if ((size_t)off >= len) return 0;
    if (off + size > len) size = len - off;
    memcpy(buf, msg + off, size);
    return size;
}
```

## 3.3 Build, mount, use, unmount

Use two terminals. Terminal A runs the daemon; terminal B uses the mount.

```console
A$ gcc -Wall -Wextra -D_FILE_OFFSET_BITS=64 hello.c $(pkg-config --cflags --libs fuse3) -o hello
A$ mkdir -p mnt
A$ ./hello -f -s mnt          # -f: stay in the foreground, -s: single thread
```

The daemon now waits for requests; terminal A shows its `stderr`.

```console
B$ ls -la mnt
total 4
drwxr-xr-x 2 root  root     0 Jan  1  1970 .
drwxr-xr-x 3 choki choki 4096 Nov 28 00:27 ..
-r--r--r-- 1 root  root    22 Jan  1  1970 hello.txt
B$ cat mnt/hello.txt
hello from user space
B$ echo x > mnt/hello.txt
bash: mnt/hello.txt: Permission denied      # our open() returned -EACCES
B$ fusermount3 -u mnt                       # daemon in A exits
```

Terminal A shows which callbacks ran, from our `fprintf(stderr, ...)` calls:

```text
[hello] getattr /
[hello] readdir /
[hello] getattr /hello.txt
[hello] read /hello.txt size=4096 off=0
```

Notes on the output:

- Owner `root` and date `1970`: our `getattr` left `st_uid`, `st_gid` and the times at 0. In the
  ext4 daemon, these come from the inode (`i_uid`, `i_mtime`, ...).
- The kernel asked for 4096 bytes although the file has 22: the kernel reads whole pages; `read`
  returns only what exists.
- `getattr` is called very often. This is normal; it is the most frequent request.

## 3.4 The command-line options you will use

| Option | Meaning |
|---|---|
| `-f` | Foreground: do not detach. You see `stderr`, and Ctrl-C unmounts. |
| `-s` | Single-threaded: one request at a time. **We always use this** (Chapter 5). |
| `-d` | Debug: print every kernel request and reply (implies `-f`). |
| `-o ro` | Mount read-only. Useful for the first milestone. |
| `-o default_permissions` | The kernel checks permission bits from `getattr` itself. |
| `-o auto_unmount` | Unmount automatically if the daemon dies. |

Without `-f`, the daemon goes into the background and its `stderr` is lost. Do not run it that way
while developing.
