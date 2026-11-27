# FUSE: A Short Tutorial Book

This book explains how our ext4 implementation runs as an ordinary user program, and how it is
mounted, used and debugged without changing or recompiling the Linux kernel.

It assumes that you know C and the on-disk format from the presentation. It does not assume any
knowledge of kernels or of FUSE.

| Chapter | Content |
|---|---|
| [1. How a file system is reached](01-kernel-and-vfs.md) | System calls, the VFS, and why a file system is normally kernel code |
| [2. How FUSE works](02-how-fuse-works.md) | `/dev/fuse`, the kernel module, `libfuse`, `fusermount3`, the life of one request |
| [3. First mount: hello](03-first-mount.md) | Install, compile, mount, inspect and unmount a 90-line file system |
| [4. The libfuse API](04-libfuse-api.md) | `struct fuse_operations`, the callbacks we implement, errors, caching |
| [5. Our program: ext4 on an image file](05-our-design.md) | How the presentation's layers connect to FUSE |
| [6. Debugging](06-debugging.md) | Logs, `gdb`, sanitizers, `debugfs`, `e2fsck`, crash testing, stuck mounts |
| [7. Daily workflow cheat sheet](07-cheat-sheet.md) | The commands of the edit, build, test loop on one page |

The complete example of Chapter 3 is in [`examples/hello.c`](examples/hello.c).

All commands were run on Ubuntu 24.04 under WSL2 (kernel 6.18), with `libfuse` 3.14 and
`e2fsprogs` 1.47. Outputs of the system tools and of the hello example are real outputs from that
machine. Output of `ext4fuse` itself shows the planned format; the program does not exist yet.
