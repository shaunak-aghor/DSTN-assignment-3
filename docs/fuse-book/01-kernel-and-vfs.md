# 1. How a file system is reached

## 1.1 User space and kernel space

A Linux system runs code at two privilege levels.

- **User space.** Normal programs: `ls`, `cat`, a text editor, our program. A user program cannot
  touch hardware or the memory of other programs directly.
- **Kernel space.** The kernel: process scheduling, memory management, device drivers and file
  systems. Kernel code has full access to the machine; a bug in it can crash the whole system.

A user program asks the kernel for a service with a **system call** (`open`, `read`, `write`,
`mkdir`, `unlink`, `rename`, `stat`, ...). The system call switches the CPU into kernel mode, the
kernel does the work, and control returns to the program with a result or an error number
(`errno`).

## 1.2 The Virtual File System (VFS)

Linux supports many file systems (ext4, xfs, btrfs, vfat, nfs, ...). Programs do not know which
one they use: `cat /home/a.txt` makes the same system calls on every one of them. The layer that
makes this possible is the **VFS**.

```
  cat /home/a.txt
        |
        |  open("/home/a.txt"), read(fd, buf, 4096)
        v
+---------------------------------------------------------------+
| VFS (kernel)                                                  |
|  - splits the path into components: "home", "a.txt"           |
|  - for each component asks the file system: LOOKUP(dir, name) |
|  - checks permissions, keeps caches (dentries, inodes, pages) |
|  - calls the file system's read/write/mkdir/... functions     |
+---------------------------------------------------------------+
        |                |                 |
        v                v                 v
     ext4 (C)          xfs (C)          vfat (C)      <- kernel code
        |
        v
   block device (/dev/sda1)
```

Every file system registers a table of functions with the VFS (`lookup`, `create`, `mkdir`,
`read_iter`, `write_iter`, `unlink`, `rename`, ...). The VFS calls them when a program makes a
system call.

## 1.3 Why this is hard for a student project

To add a new file system in the classical way, you must:

1. write it as kernel code (no `printf`, no `malloc`, no standard library, no ordinary debugger);
2. build it as a kernel module that matches the exact kernel version;
3. load it as root (`insmod`).

A bug, for example a NULL pointer or an infinite loop, can then crash or freeze the whole
machine. Every test cycle can mean a reboot. On WSL2 you also do not control the kernel build.

**FUSE removes all three problems.** The next chapter explains how.
