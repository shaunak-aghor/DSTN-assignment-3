# 2. How FUSE works

**FUSE** (Filesystem in Userspace) splits a file system into two parts:

- **A small, generic kernel module** (`fuse`). It is part of the standard Linux kernel and is
  already built into the WSL2 kernel. It does not know anything about ext4. It registers itself
  with the VFS as a file system called `fuse`, and forwards every VFS request to a user program.
- **A user program** (the *daemon*), written by us. It receives the requests, does the real work
  (reads our disk image, walks extent trees, updates bitmaps) and sends back the answers.

So **we never recompile or modify the kernel**. The kernel side is already there; our whole file
system is a normal executable that we compile with `gcc` and can stop, restart and debug at any time.

Check that the module is present on your machine:

```console
$ grep fuse /proc/filesystems
        fuseblk
nodev   fuse
nodev   fusectl
$ ls -l /dev/fuse
crw-rw-rw- 1 root root 10, 229 Nov 27 22:37 /dev/fuse
```

## 2.1 The parts

```
 +------------------+        +--------------------------------------+
 |  ls / cat / cp   |        |  our daemon: ./build/debug/ext4fuse        |
 |  (any program)   |        |  +--------------------------------+  |
 +------------------+        |  | our code: fs_getattr, fs_read  |  |
          | system call      |  +--------------------------------+  |
          v                  |  | libfuse: decode / encode, loop |  |
 +------------------+        |  +--------------------------------+  |
 |       VFS        |        +-----------------|--------------------+
 +------------------+                          | read() / write()
          |                                    | on /dev/fuse
          v                                    |
 +------------------+   request queue   +-------------+
 |  fuse module     | <---------------> |  /dev/fuse  |
 +------------------+                   +-------------+
                                               ^
                                               |   pread / pwrite
                                        disk.img (an ordinary file)
```

| Part | Where | What it does |
|---|---|---|
| `fuse` kernel module | kernel | Receives VFS calls for a FUSE mount, puts them in a queue, waits for the answer |
| `/dev/fuse` | device file | The channel between the kernel module and the daemon. The daemon `read()`s a request from it and `write()`s the reply into it |
| `libfuse` (`libfuse3.so`) | user space library | Reads `/dev/fuse` in a loop, decodes the binary messages, calls our C functions, encodes the replies |
| `fusermount3` | setuid-root helper program | Performs the `mount(2)` system call for a normal user, so we do not need `sudo` |
| our daemon | user space | Implements the callbacks, for example `getattr`, `read`, `mkdir`, using our ext4 layers |

## 2.2 Mounting

**Mounting** attaches a file system to a directory (the *mount point*). After mounting, every path
under that directory is served by that file system.

The kernel's `mount(2)` call normally needs root. FUSE handles this with `fusermount3`:

1. Our daemon starts and calls `fuse_main()` (or `fuse_session_mount()`) in libfuse.
2. libfuse runs `fusermount3`, which is installed setuid root.
3. `fusermount3` opens `/dev/fuse`, calls `mount(2)` with file system type `fuse.<name>`, and
   passes the open `/dev/fuse` file descriptor back to the daemon through a Unix socket.
4. The daemon now owns that descriptor and starts its request loop.

You can see the mount in the mount table:

```console
$ mount | grep fuse.hello
.../hello on .../hello/mnt type fuse.hello (rw,nosuid,nodev,relatime,user_id=1000,group_id=1000)
```

A normal user can mount only on a directory they own. By default, **only the user who mounted it
can access the mount**, even root cannot. Option `-o allow_other` changes this, and requires
`user_allow_other` in `/etc/fuse.conf`. We do not need it.

**Unmounting** is `fusermount3 -u <mountpoint>`. The kernel sends a final `DESTROY` request; libfuse
calls our `destroy` callback (where we flush and close the image) and the daemon exits.

## 2.3 The life of one request

Take `cat mnt/hello.txt`. The real trace of the example in Chapter 3, started with `-d`
(debug), shows every message:

```text
unique: 4, opcode: LOOKUP (1), nodeid: 1, insize: 50, pid: 10032
LOOKUP /hello.txt
   NODEID: 2
   unique: 4, success, outsize: 144
unique: 6, opcode: OPEN (14), nodeid: 2, insize: 48, pid: 10032
   unique: 6, success, outsize: 32
unique: 8, opcode: GETATTR (3), nodeid: 2, insize: 56, pid: 10032
   unique: 8, success, outsize: 120
unique: 12, opcode: READ (15), nodeid: 2, insize: 80, pid: 10032
   unique: 12, success, outsize: 38
unique: 16, opcode: FLUSH (25), nodeid: 2, insize: 64, pid: 10032
   unique: 16, error: -38 (Function not implemented), outsize: 16
unique: 18, opcode: RELEASE (18), nodeid: 2, insize: 64, pid: 0
   unique: 18, success, outsize: 16
```

Step by step:

1. `cat` calls `open("mnt/hello.txt")`. The VFS sees that `mnt` is a FUSE mount.
2. The VFS needs the inode of `hello.txt` in the root. The fuse module queues `LOOKUP(nodeid 1,
   "hello.txt")`; nodeid 1 is always the root of the mount. The process `cat` (pid 10032) sleeps.
3. The daemon reads the request from `/dev/fuse`. libfuse turns nodeid 1 + `"hello.txt"` into the
   path `/hello.txt` and calls our `getattr("/hello.txt")`.
4. Our function fills a `struct stat` and returns 0. libfuse assigns nodeid 2 to this file and
   writes the reply to `/dev/fuse`.
5. The kernel wakes `cat`. The same exchange follows for `OPEN`, `GETATTR`, `READ` (our `read`
   callback copies 22 bytes), `FLUSH` (on `close`) and `RELEASE` (last close).
6. `FLUSH` returned `-38` (`ENOSYS`, "not implemented") because the example has no `flush`
   callback. This is harmless: the kernel treats a missing `flush` as success.

Every number in the trace has a meaning:

- `unique` is the request id; the reply carries the same id.
- `opcode` is the operation. The kernel has about 50 opcodes; libfuse maps them to callbacks.
- `nodeid` is the kernel's handle for a file. It is **not** our ext4 inode number unless we ask for
  that with the `use_ino` option (Chapter 4).
- `pid` is the process that made the system call.

## 2.4 Consequences for us

- **A bug in our code cannot crash the machine.** If the daemon crashes, only the mount becomes
  unusable (`Transport endpoint is not connected`). We unmount it and start again.
- **We use the normal tools:** `printf`, `gdb`, `valgrind`, AddressSanitizer.
- **The kernel still caches.** The VFS keeps attributes, directory entries and file pages in memory.
  For debugging we switch these caches off (Chapter 4), so every system call reaches our code.
- **Performance is lower** than an in-kernel file system, because each request crosses between
  kernel and user space twice. This does not matter for the project.
- **We store the file system in an image file** (`disk.img`), not on a real partition. For our
  daemon the image is just a file that it reads and writes with `pread`/`pwrite` at byte offset
  `block * B`. The same image is a valid ext4 image for the Linux tools (`mkfs.ext4`, `debugfs`,
  `e2fsck`, `dumpe2fs`), which we use to create it and to check our results.
